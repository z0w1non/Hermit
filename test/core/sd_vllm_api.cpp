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
#include "test_support.hpp"


#include "core/loopback_http_server.hpp"

TEST(ExceptionSafeMain, maps_stable_diffusion_img2img_files_and_options_to_cli_request)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-stable-diffusion-img2img-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root / "inputs");
    for (const auto& [name, bytes] : std::vector<std::pair<std::string, std::string>>{
        { "source.png", "source-image" }, { "mask.png", "mask-image" } })
    {
        std::ofstream input{ output_root / "inputs" / name, std::ios::binary };
        ASSERT_TRUE(input.is_open());
        input.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/custom/img2img");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("prompt"), "paint a mountain");
        EXPECT_EQ(body.at("negative_prompt"), "low detail");
        EXPECT_EQ(body.at("init_images").size(), 1U);
        EXPECT_EQ(body.at("init_images").at(0), "c291cmNlLWltYWdl");
        EXPECT_EQ(body.at("mask"), "bWFzay1pbWFnZQ==");
        EXPECT_EQ(body.at("image_cfg_scale"), 1.4);
        EXPECT_EQ(body.at("resize_mode"), 2);
        EXPECT_EQ(body.at("mask_blur_x"), 9);
        EXPECT_EQ(body.at("mask_blur_y"), 7);
        EXPECT_FALSE(body.contains("mask_blur"));
        EXPECT_EQ(body.at("mask_round"), false);
        EXPECT_EQ(body.at("inpainting_fill"), 2);
        EXPECT_EQ(body.at("inpainting_mask_invert"), 1);
        EXPECT_EQ(body.at("initial_noise_multiplier"), 1.3);
        EXPECT_EQ(body.at("denoising_strength"), 0.27);
        EXPECT_EQ(body.at("steps"), 18);
        EXPECT_EQ(body.at("force_task_id"), "forced-img2img-task");
        EXPECT_EQ(body.at("sampler_name"), "Euler");
        EXPECT_EQ(body.at("seed"), 1234);
        EXPECT_EQ(body.at("seed_resize_from_h"), 512);
        EXPECT_EQ(body.at("seed_resize_from_w"), 720);
        EXPECT_EQ(body.at("inpaint_full_res"), true);
        EXPECT_EQ(body.at("inpaint_full_res_padding"), 12);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"images":["aW1hZ2U="]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "generate", "--backend", "stable-diffusion-webui", "--stable-diffusion-webui-mode", "img2img",
        "--stable-diffusion-webui-host", "127.0.0.1", "--stable-diffusion-webui-port", server.port(),
        "--stable-diffusion-webui-img2img-target", "/custom/img2img", "--stable-diffusion-webui-prompt", "paint a mountain",
        "--stable-diffusion-webui-negative-prompt", "low detail", "--stable-diffusion-webui-initial-images", "inputs/source.png",
        "--stable-diffusion-webui-mask", "inputs/mask.png",
        "--stable-diffusion-webui-image-guidance-scale", "1.4", "--stable-diffusion-webui-resize-mode", "2",
        "--stable-diffusion-webui-mask-blur-x", "9", "--stable-diffusion-webui-mask-blur-y", "7",
        "--stable-diffusion-webui-mask-round", "false", "--stable-diffusion-webui-inpainting-fill", "2",
        "--stable-diffusion-webui-inpainting-mask-invert", "1", "--stable-diffusion-webui-initial-noise-multiplier", "1.3",
        "--stable-diffusion-webui-denoising-strength", "0.27",
        "--stable-diffusion-webui-steps", "18", "--stable-diffusion-webui-sampler-name", "Euler", "--seed", "1234",
        "--stable-diffusion-webui-force-task-id", "forced-img2img-task",
        "--stable-diffusion-webui-seed-resize-from-height", "480",
        "--stable-diffusion-webui-img2img-seed-resize-from-width", "720", "--path-base", output_root.string(), "--logging-file", "",
        "--stable-diffusion-webui-img2img-seed-resize-from-height", "512", "--stable-diffusion-webui-inpaint-full-resolution",
        "--stable-diffusion-webui-inpaint-full-resolution-padding", "12",
        "--stable-diffusion-webui-output-file", "renders/result.png" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "renders" / "result.png", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), "image");
}

TEST(ExceptionSafeMain, maps_koboldcpp_openai_image_generation_routes_to_cli_requests)
{
    const auto root = std::filesystem::current_path() / "runtime-koboldcpp-image-generation-alias-test";
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    struct TestCase
    {
        std::string option_path;
        std::string request_path;
    };
    const std::vector<TestCase> cases{
        { "", "/v1/images/generations" },
        { "/images/generations", "/images/generations" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case{ cases[request_index++] };
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), test_case.request_path);
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-openai-alias");
        EXPECT_EQ(nlohmann::json::parse(request.body()).at("prompt"), "blue square");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"created":1,"data":[{"b64_json":"iVBORw0KGgo="}]})";
        return response;
    } };
    for (std::size_t index{}; index < cases.size(); ++index)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(),
            "--request-json", R"({"prompt":"blue square"})", "--http-headers",
            R"({"X-Proxy-Token":"kobold-openai-alias"})",
            "--output-file", "image-" + std::to_string(index) + ".png", "--path-base", root.string(), "--logging-file", "" };
        if (!cases[index].option_path.empty())
            arguments.insert(arguments.end(), { "--http-path", cases[index].option_path });
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << cases[index].request_path;
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    for (std::size_t index{}; index < cases.size(); ++index)
    {
        std::ifstream output{ root / ("image-" + std::to_string(index) + ".png"), std::ios::binary };
        ASSERT_TRUE(output.is_open());
        EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }),
            (std::string{ "\x89PNG\r\n\x1a\n", 8 }));
    }
}

TEST(ExceptionSafeMain, maps_koboldcpp_a1111_image_generation_route_to_cli_request)
{
    const auto root = std::filesystem::current_path() / "runtime-koboldcpp-a1111-image-generation-test";
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/sdapi/v1/txt2img");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-a1111-image");
        EXPECT_EQ(nlohmann::json::parse(request.body()),
            nlohmann::json::parse(R"({"prompt":"blue square","steps":20,"extension_field":true})"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"images":["iVBORw0KGgo="],"parameters":{},"info":"{}","animated":false,"extra_data":"","final_frame":""})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-path", "/sdapi/v1/txt2img",
        "--request-json", R"({"prompt":"blue square","steps":20,"extension_field":true})",
        "--http-headers", R"({"X-Proxy-Token":"kobold-a1111-image"})", "--output-file", "renders/a1111.png",
        "--path-base", root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ root / "renders" / "a1111.png", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\x89PNG\r\n\x1a\n", 8 }));
}

TEST(ExceptionSafeMain, saves_single_koboldcpp_generated_image_with_png_extension)
{
    const auto root = std::filesystem::current_path() / "runtime-koboldcpp-image-output-test";
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    const std::string body{ R"({"created":1,"data":[{"b64_json":"iVBORw0KGgo="}]})" };
    LoopbackHttpServer server{ [&body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.target(), "/v1/images/generations");
        EXPECT_EQ(nlohmann::json::parse(request.body()).at("prompt"), "blue square");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "koboldcpp", "--request-json",
        R"({"prompt":"blue square"})", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--path-base", root.string(), "--logging-file", "", "--output-file", "renders/image.custom" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ root / "renders" / "image.custom", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\x89PNG\r\n\x1a\n", 8 }));
}

TEST(ExceptionSafeMain, saves_single_vllm_generated_image_with_format_extension)
{
    const auto root = std::filesystem::current_path() / "runtime-vllm-single-image-output-test";
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    const std::string body{ R"({"created":1,"data":[{"b64_json":"/9j/4A=="}]})" };
    LoopbackHttpServer server{ [&body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.target(), "/v1/images/generations");
        EXPECT_EQ(nlohmann::json::parse(request.body()).at("output_format"), "jpeg");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "generate", "--backend", "vllm", "--model", "image-model",
        "--request-json", R"({"prompt":"blue square","output_format":"jpeg"})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", root.string(), "--logging-file", "", "--output-file", "renders/image" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ root / "renders" / "image.jpg", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\xff\xd8\xff\xe0", 4 }));
}

TEST(ExceptionSafeMain, saves_koboldcpp_edited_image_after_multipart_upload)
{
    const auto root = std::filesystem::current_path() / "runtime-koboldcpp-image-edit-output-test";
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    std::filesystem::create_directories(root);
    { std::ofstream input{ root / "source.png", std::ios::binary }; input << "source-image"; }
    const std::string body{ R"({"created":1,"data":[{"b64_json":"iVBORw0KGgo="}]})" };
    LoopbackHttpServer server{ [&body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/images/edits");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-image-edit");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data;"));
        EXPECT_THAT(request.body(), testing::HasSubstr("filename=\"image.png\""));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"prompt\"\r\n\r\nblue background"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"model\"\r\n\r\nimage-edit-model"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "edit", "--backend", "koboldcpp", "--input-image", "source.png",
        "--request-json", R"({"prompt":"blue background","model":"image-edit-model"})",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--http-headers", R"({"X-Proxy-Token":"vllm-image-edit"})",
        "--path-base", root.string(), "--logging-file", "", "--output-file", "renders/edited.custom" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ root / "renders" / "edited.custom", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\x89PNG\r\n\x1a\n", 8 }));
}

TEST(ExceptionSafeMain, maps_koboldcpp_openai_image_edit_alias_to_cli_request)
{
    const auto root = std::filesystem::current_path() / "runtime-koboldcpp-image-edit-alias-test";
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    std::filesystem::create_directories(root);
    { std::ofstream input{ root / "source.png", std::ios::binary }; input << "source-image"; }
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/images/edits");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data;"));
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-edit-alias");
        EXPECT_THAT(request.body(), testing::HasSubstr("filename=\"image.png\""));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"prompt\"\r\n\r\nblue background"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"created":1,"data":[{"b64_json":"iVBORw0KGgo="}]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "edit", "--backend", "koboldcpp", "--input-image", "source.png",
        "--request-json", R"({"prompt":"blue background"})", "--http-path", "/images/edits",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--http-headers", R"({"X-Proxy-Token":"kobold-edit-alias"})", "--output-file", "edited.custom",
        "--path-base", root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ root / "edited.custom", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\x89PNG\r\n\x1a\n", 8 }));
}

TEST(ExceptionSafeMain, maps_koboldcpp_a1111_image_edit_route_to_cli_request)
{
    const auto root = std::filesystem::current_path() / "runtime-koboldcpp-a1111-image-edit-test";
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    std::filesystem::create_directories(root);
    { std::ofstream input{ root / "source.png", std::ios::binary }; input << "source-image"; }
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/sdapi/v1/img2img");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-a1111-edit");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("prompt"), "blue background");
        EXPECT_DOUBLE_EQ(body.at("denoising_strength").get<double>(), 0.4);
        EXPECT_EQ(body.at("vendor_field"), true);
        EXPECT_EQ(body.at("init_images"), nlohmann::json::array({ "c291cmNlLWltYWdl" }));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"images":["iVBORw0KGgo="],"parameters":{},"info":"{}","animated":false,"extra_data":"","final_frame":""})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "edit", "--backend", "koboldcpp", "--input-image", "source.png",
        "--request-json", R"({"prompt":"blue background","denoising_strength":0.4,"vendor_field":true})",
        "--http-path", "/sdapi/v1/img2img", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--http-headers", R"({"X-Proxy-Token":"kobold-a1111-edit"})", "--output-file", "renders/edited.custom",
        "--path-base", root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ root / "renders" / "edited.custom", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\x89PNG\r\n\x1a\n", 8 }));
}

TEST(ExceptionSafeMain, saves_vllm_edited_image_with_mime_extension)
{
    const auto root = std::filesystem::current_path() / "runtime-vllm-image-edit-output-test";
    std::filesystem::remove_all(root);
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::filesystem::remove_all(path); } } cleanup{ root };
    std::filesystem::create_directories(root);
    { std::ofstream input{ root / "source.png", std::ios::binary }; input << "source-image"; }
    const std::string body{ R"({"created":1,"data":[{"b64_json":"iVBORw0KGgo="}]})" };
    LoopbackHttpServer server{ [&body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.target(), "/v1/images/edits");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data;"));
        EXPECT_THAT(request.body(), testing::HasSubstr("filename=\"image.png\""));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "edit", "--backend", "vllm", "--model", "image-edit-model",
        "--input-image", "source.png", "--request-json", R"({"prompt":"make it blue"})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "vllm-image-edit-key", "--http-headers",
        R"({"X-Proxy-Token":"vllm-image-edit"})", "--path-base", root.string(), "--logging-file", "", "--output-file", "renders/edited" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ root / "renders" / "edited.png", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\x89PNG\r\n\x1a\n", 8 }));
}

TEST(ExceptionSafeMain, streams_vllm_omni_image_edit_to_cli_and_saves_image)
{
    const std::filesystem::path root{ std::filesystem::current_path() / "runtime-vllm-omni-image-edit-stream-test" };
    std::filesystem::remove_all(root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ root };
    std::filesystem::create_directories(root);
    { std::ofstream image{ root / "source.png", std::ios::binary }; image << "source-image"; }
    { std::ofstream mask{ root / "mask.png", std::ios::binary }; mask << "mask-image"; }
    const std::string png_base64{ "iVBORw0KGgo=" };
    const std::string events{
        "data: {\"object\":\"image.edit.chunk\",\"type\":\"ar_delta\",\"delta\":\"edited text\"}\n\n"
        "data: {\"object\":\"image.edit.chunk\",\"type\":\"image\",\"data\":[{\"b64_json\":\"" + png_base64
        + "\"}]}\n\n"
        "data: [DONE]\n\n" };
    LoopbackHttpServer server{ [&events](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/images/edits");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-image-edit-stream-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-image-edit-stream");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"image\"; filename=\"image.png\""));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"mask_image\"; filename=\"image.png\""));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"prompt\"\r\n\r\nmake it blue"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"model\"\r\n\r\nimage-edit-model"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"stream\"\r\n\r\ntrue"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/event-stream; charset=utf-8");
        response.body() = events;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "edit", "--backend", "vllm", "--model", "image-edit-model",
        "--input-image", "source.png", "--input-mask", "mask.png", "--request-json",
        R"({"prompt":"make it blue","stream":true})", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--api-key", "vllm-image-edit-stream-key", "--http-headers", R"({"X-Proxy-Token":"vllm-image-edit-stream"})",
        "--path-base", root.string(), "--logging-file", "", "--output-file", "renders/edited" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "edited text");
    std::ifstream output{ root / "renders" / "edited.png", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }),
        (std::string{ "\x89PNG\r\n\x1a\n", 8 }));
}

TEST(ExceptionSafeMain, maps_vllm_omni_image_segmentation_to_cli_request)
{
    const std::filesystem::path root{ std::filesystem::current_path() / "runtime-vllm-omni-image-segmentation-test" };
    std::filesystem::remove_all(root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ root };
    std::filesystem::create_directories(root / "inputs");
    {
        std::ofstream image{ root / "inputs" / "input.png", std::ios::binary };
        ASSERT_TRUE(image.is_open());
        image.write("IMAGE-DATA", 10);
    }
    const std::string response_body{ R"({"created":1793201902,"model":"facebook/sam3","width":1280,"height":720,"mask_format":"png","data":[{"score":0.93,"box":[118.2,335,412.7,561.9],"mask":"iVBORw0KGgo="}]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/images/segmentations");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-image-segmentation-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-image-segmentation");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"image\"; filename=\"image.png\""));
        EXPECT_THAT(request.body(), testing::HasSubstr("\r\n\r\nIMAGE-DATA\r\n"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"prompt\"\r\n\r\nyellow taxi"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"score_threshold\"\r\n\r\n0.6"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"mask_format\"\r\n\r\npng"));
        EXPECT_THAT(request.body(), testing::HasSubstr("name=\"model\"\r\n\r\nfacebook/sam3"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "images", "segment", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "vllm-image-segmentation-key", "--http-headers",
        R"({"X-Proxy-Token":"vllm-image-segmentation"})", "--input-image", "inputs/input.png", "--model", "facebook/sam3",
        "--request-json", R"({"prompt":"yellow taxi","score_threshold":0.6,"mask_format":"png"})",
        "--path-base", root.string(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(nlohmann::json::parse(cout.str()), nlohmann::json::parse(response_body));
}

TEST(ExceptionSafeMain, maps_lmstudio_responses_stream_to_cli_sse)
{
    const std::string events{ "event: response.created\ndata: {\"type\":\"response.created\"}\n\n"
        "event: response.output_text.delta\ndata: {\"type\":\"response.output_text.delta\",\"delta\":\"hello\"}\n\n"
        "event: response.completed\ndata: {\"type\":\"response.completed\"}\n\n" };
    LoopbackHttpServer server{ [&events](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/responses");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-responses-stream-key");
        EXPECT_EQ(request["X-Proxy-Token"], "responses-stream-cli");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "responses-stream-model");
        EXPECT_EQ(body.at("input"), "hello from CLI");
        EXPECT_TRUE(body.at("stream").get<bool>());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "text/event-stream");
        response.body() = events;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "responses", "create", "--backend", "lm-studio", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "lm-responses-stream-key", "--request-json",
        R"({"model":"responses-stream-model","input":"hello from CLI","stream":true})",
        "--http-headers", R"({"X-Proxy-Token":"responses-stream-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), events);
}

TEST(ExceptionSafeMain, maps_lmstudio_completions_routes_and_options_to_cli_requests)
{
    const auto run_case = [](const std::string& expected_target, const bool specify_legacy_target)
    {
        LoopbackHttpServer server{ [&expected_target](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), expected_target);
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-completions-key");
            EXPECT_EQ(request["X-Proxy-Token"], "completions-cli");
            const nlohmann::json body = nlohmann::json::parse(request.body());
            EXPECT_EQ(body.at("model"), "selected-completion-model");
            EXPECT_EQ(body.at("prompt"), "hello from CLI");
            EXPECT_EQ(body.at("max_tokens"), 18);
            EXPECT_DOUBLE_EQ(body.at("temperature").get<double>(), 0.4);
            EXPECT_DOUBLE_EQ(body.at("top_p").get<double>(), 0.7);
            EXPECT_EQ(body.at("stop"), nlohmann::json::array({ "STOP" }));
            EXPECT_EQ(body.at("vendor_extension"), "kept");
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"id":"cmpl_cli","object":"text_completion","choices":[{"text":"answer","index":0,"finish_reason":"stop"}]})";
            return response;
        } };
        std::vector<std::string> argv{ "Hermit.exe", "completions", "create", "--backend", "lm-studio",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "lm-completions-key",
            "--request-json", R"({"model":"original-model","prompt":"hello from CLI","vendor_extension":"kept"})",
            "--model", "selected-completion-model", "--max-tokens", "18", "--temperature", "0.4", "--top-p", "0.7",
            "--stop-sequence", "STOP", "--http-headers", R"({"X-Proxy-Token":"completions-cli"})", "--logging-file", "" };
        if (specify_legacy_target)
        {
            argv.insert(argv.end() - 2, { "--http-path", "/api/v0/completions" });
        }
        CommandLineArgs args{ argv };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        server.Finish();
    };
    run_case("/v1/completions", false);
    run_case("/api/v0/completions", true);
}

TEST(ExceptionSafeMain, maps_lmstudio_chat_completions_routes_and_options_to_cli_requests)
{
    const auto run_case = [](const std::string& expected_target, const bool specify_legacy_target)
    {
        LoopbackHttpServer server{ [&expected_target](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), expected_target);
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-chat-completions-key");
            EXPECT_EQ(request["X-Proxy-Token"], "chat-completions-cli");
            const nlohmann::json body = nlohmann::json::parse(request.body());
            EXPECT_EQ(body.at("model"), "selected-chat-model");
            EXPECT_EQ(body.at("messages"), nlohmann::json::array({ nlohmann::json{ { "role", "user" }, { "content", "hello" } } }));
            EXPECT_EQ(body.at("max_tokens"), 24);
            EXPECT_DOUBLE_EQ(body.at("temperature").get<double>(), 0.3);
            EXPECT_DOUBLE_EQ(body.at("top_p").get<double>(), 0.75);
            EXPECT_EQ(body.at("seed"), 42);
            EXPECT_EQ(body.at("stop"), nlohmann::json::array({ "END", "<DONE>" }));
            EXPECT_DOUBLE_EQ(body.at("frequency_penalty").get<double>(), 0.1);
            EXPECT_DOUBLE_EQ(body.at("presence_penalty").get<double>(), -0.2);
            EXPECT_TRUE(body.at("custom_extension").get<bool>());
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"id":"chatcmpl_cli","object":"chat.completion","choices":[{"index":0,"message":{"role":"assistant","content":"hello"},"finish_reason":"stop"}]})";
            return response;
        } };
        std::vector<std::string> argv{ "Hermit.exe", "chat-completions", "create", "--backend", "lm-studio",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "lm-chat-completions-key",
            "--request-json", R"({"model":"original-model","messages":[{"role":"user","content":"hello"}],"custom_extension":true})",
            "--model", "selected-chat-model", "--max-tokens", "24", "--temperature", "0.3", "--top-p", "0.75",
            "--seed", "42", "--stop-sequence", "END", "<DONE>", "--frequency-penalty", "0.1",
            "--presence-penalty", "-0.2", "--http-headers", R"({"X-Proxy-Token":"chat-completions-cli"})",
            "--logging-file", "" };
        if (specify_legacy_target)
        {
            argv.insert(argv.end() - 2, { "--http-path", "/api/v0/chat/completions" });
        }
        CommandLineArgs args{ argv };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        server.Finish();
    };
    run_case("/v1/chat/completions", false);
    run_case("/api/v0/chat/completions", true);
}

TEST(ExceptionSafeMain, maps_lmstudio_completions_stream_routes_to_cli_sse)
{
    const auto run_case = [](const std::string& expected_target, const bool specify_legacy_target)
    {
        const std::string events{
            "data: {\"id\":\"cmpl_stream\",\"object\":\"text_completion\",\"choices\":[{\"index\":0,\"text\":\"hello\",\"finish_reason\":null}]}\n\n"
            "data: {\"id\":\"cmpl_stream\",\"object\":\"text_completion\",\"choices\":[{\"index\":0,\"text\":\"\",\"finish_reason\":\"stop\"}]}\n\n"
            "data: [DONE]\n\n" };
        LoopbackHttpServer server{ [&events, &expected_target](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), expected_target);
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-completion-stream-key");
            EXPECT_EQ(request["X-Proxy-Token"], "completion-stream-cli");
            const nlohmann::json body = nlohmann::json::parse(request.body());
            EXPECT_EQ(body.at("model"), "completion-stream-model");
            EXPECT_EQ(body.at("prompt"), "hello from CLI");
            EXPECT_TRUE(body.at("stream").get<bool>());
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "text/event-stream");
            response.body() = events;
            return response;
        } };
        std::vector<std::string> argv{ "Hermit.exe", "completions", "create", "--backend", "lm-studio",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "lm-completion-stream-key",
            "--request-json", R"({"model":"completion-stream-model","prompt":"hello from CLI","stream":true})",
            "--http-headers", R"({"X-Proxy-Token":"completion-stream-cli"})", "--logging-file", "" };
        if (specify_legacy_target)
        {
            argv.insert(argv.end() - 2, { "--http-path", "/api/v0/completions" });
        }
        CommandLineArgs args{ argv };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        server.Finish();
        EXPECT_EQ(cout.str(), events);
    };
    run_case("/v1/completions", false);
    run_case("/api/v0/completions", true);
}

TEST(ExceptionSafeMain, maps_lmstudio_chat_completions_stream_to_cli_sse)
{
    const std::string events{
        "data: {\"id\":\"chatcmpl_stream\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"index\":0,\"delta\":{\"content\":\"hello\"},\"finish_reason\":null}]}\n\n"
        "data: {\"id\":\"chatcmpl_stream\",\"object\":\"chat.completion.chunk\",\"choices\":[{\"index\":0,\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
        "data: [DONE]\n\n" };
    const auto run_case = [&events](const std::string& expected_target, const bool specify_legacy_target)
    {
        LoopbackHttpServer server{ [&events, &expected_target](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), expected_target);
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-chat-stream-key");
            EXPECT_EQ(request["X-Proxy-Token"], "chat-stream-cli");
            const nlohmann::json body = nlohmann::json::parse(request.body());
            EXPECT_EQ(body.at("model"), "chat-stream-model");
            EXPECT_EQ(body.at("messages").at(0).at("content"), "hello from CLI");
            EXPECT_TRUE(body.at("stream").get<bool>());
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "text/event-stream");
            response.body() = events;
            return response;
        } };
        std::vector<std::string> argv{ "Hermit.exe", "chat-completions", "create", "--backend", "lm-studio",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "lm-chat-stream-key",
            "--request-json", R"({"model":"chat-stream-model","messages":[{"role":"user","content":"hello from CLI"}],"stream":true})",
            "--http-headers", R"({"X-Proxy-Token":"chat-stream-cli"})", "--logging-file", "" };
        if (specify_legacy_target)
        {
            argv.insert(argv.end() - 2, { "--http-path", "/api/v0/chat/completions" });
        }
        CommandLineArgs args{ argv };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        server.Finish();
        EXPECT_EQ(cout.str(), events);
    };
    run_case("/v1/chat/completions", false);
    run_case("/api/v0/chat/completions", true);
}

TEST(ExceptionSafeMain, maps_textgen_embeddings_options_to_cli_request)
{
    const std::string response_body{
        R"({"data":[{"embedding":[0.1,0.2]},{"embedding":[0.3,0.4]}]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/embeddings");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer textgen-embedding-key");
        EXPECT_EQ(request["X-Proxy-Token"], "textgen-embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ "first input", "second input" }));
        EXPECT_EQ(body.at("encoding_format"), "float");
        EXPECT_FALSE(body.contains("model"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "text-generation-webui", "--backend-host",
        "127.0.0.1", "--backend-port", server.port(), "--prompt", "fallback prompt", "--embedding-input",
        "first input", "second input",
        "--api-key", "textgen-embedding-key", "--http-headers", R"({"X-Proxy-Token":"textgen-embeddings"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_textgen_embedding_prompt_to_cli_request)
{
    const std::string response_body{ R"({"data":[{"embedding":[0.1,0.2]}]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("input"), "single prompt input");
        EXPECT_EQ(body.at("encoding_format"), "float");
        EXPECT_FALSE(body.contains("model"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "text-generation-webui", "--backend-host",
        "127.0.0.1", "--backend-port", server.port(), "--prompt", "single prompt input", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_textgen_embedding_token_ids_to_cli_request)
{
    const std::string response_body{ R"({"data":[{"embedding":[0.1]},{"embedding":[0.2]}]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/embeddings");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer textgen-embedding-key");
        EXPECT_EQ(request["X-Proxy-Token"], "textgen-embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ nlohmann::json::array({ 11, 12 }),
            nlohmann::json::array({ 21, 22, 23 }) }));
        EXPECT_EQ(body.at("encoding_format"), "float");
        EXPECT_FALSE(body.contains("model"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "text-generation-webui", "--backend-host",
        "127.0.0.1", "--backend-port", server.port(), "--embedding-token-ids", "[[11,12],[21,22,23]]",
        "--api-key", "textgen-embedding-key", "--http-headers", R"({"X-Proxy-Token":"textgen-embeddings"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_lmstudio_openai_embeddings_options_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/embeddings");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-embedding-key");
        EXPECT_EQ(request["X-Proxy-Token"], "openai-embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ "first input", "second input" }));
        EXPECT_EQ(body.at("encoding_format"), "float");
        EXPECT_EQ(body.at("dimensions"), 2);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"object":"list","data":[{"object":"embedding","embedding":[0.1,0.2],"index":0},{"object":"embedding","embedding":[0.3,0.4],"index":1}],"model":"embed-model","usage":{"prompt_tokens":4,"total_tokens":4}})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "lm-studio", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "embed-model", "--embedding-input", "first input", "second input",
        "--embedding-options", R"({"dimensions":2})", "--api-key", "lm-embedding-key",
        "--http-headers", R"({"X-Proxy-Token":"openai-embeddings"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_lmstudio_rest_v0_embeddings_options_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/v0/embeddings");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-rest-v0-embedding-key");
        EXPECT_EQ(request["X-Proxy-Token"], "rest-v0-embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("input"), "single REST v0 input");
        EXPECT_EQ(body.at("user"), "cli-user");
        EXPECT_FALSE(body.contains("encoding_format"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"object":"list","data":[{"object":"embedding","embedding":[-0.1,0.2],"index":0}],"model":"embed-model","usage":{"prompt_tokens":3,"total_tokens":3}})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "lm-studio", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "embed-model", "--prompt", "single REST v0 input",
        "--embedding-target", "/api/v0/embeddings", "--embedding-options", R"({"user":"cli-user"})",
        "--api-key", "lm-rest-v0-embedding-key", "--http-headers", R"({"X-Proxy-Token":"rest-v0-embeddings"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_embeddings_options_to_cli_request)
{
    const std::string response_body{
        R"({"object":"list","data":[{"object":"embedding","embedding":[0.1,0.2],"index":0},{"object":"embedding","embedding":[0.3,0.4],"index":1}],"model":"embed-model","usage":{"prompt_tokens":4,"total_tokens":4}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/embeddings");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-embedding-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ "first input", "second input" }));
        EXPECT_EQ(body.at("encoding_format"), "float");
        EXPECT_EQ(body.at("dimensions"), 2);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "embed-model", "--embedding-input", "first input", "second input",
        "--embedding-options", R"({"dimensions":2})", "--api-key", "vllm-embedding-key",
        "--http-headers", R"({"X-Proxy-Token":"vllm-embeddings"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_vllm_multimodal_embedding_input_override_to_cli_request)
{
    const nlohmann::json messages = nlohmann::json::parse(
        R"([{"role":"user","content":[{"type":"image_url","image_url":{"url":"data:image/png;base64,AA=="}},{"type":"text","text":"Describe this image"}]}])");
    const std::string response_body{
        R"({"object":"list","data":[{"object":"embedding","embedding":[0.1,0.2],"index":0}],"model":"embed-model","usage":{"prompt_tokens":3,"total_tokens":3}})" };
    LoopbackHttpServer server{ [&messages, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("input"), messages);
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("encoding_format"), "float");
        EXPECT_FALSE(body.contains("messages"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    const std::string options{ nlohmann::json{ { "input", messages }, { "dimensions", 2 } }.dump() };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "embed-model", "--embedding-options", options, "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_vllm_embeddings_token_ids_to_cli_request)
{
    const std::string response_body{
        R"({"object":"list","data":[{"object":"embedding","embedding":[0.1,0.2],"index":0},{"object":"embedding","embedding":[0.3,0.4],"index":1}],"model":"embed-model","usage":{"prompt_tokens":5,"total_tokens":5}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/embeddings");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-embedding-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-token-ids");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ nlohmann::json::array({ 11, 12 }),
            nlohmann::json::array({ 21, 22, 23 }) }));
        EXPECT_EQ(body.at("encoding_format"), "float");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "embed-model", "--embedding-token-ids", "[[11,12],[21,22,23]]",
        "--api-key", "vllm-embedding-key", "--http-headers", R"({"X-Proxy-Token":"vllm-token-ids"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_native_embeddings_options_to_cli_request)
{
    const std::string response_body{
        R"({"model":"embed-model","embeddings":[[0.1,0.2],[0.3,0.4]],"total_duration":12,"prompt_eval_count":4})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/embed");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-embedding-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-native-embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ "first input", "second input" }));
        EXPECT_EQ(body.at("dimensions"), 2);
        EXPECT_FALSE(body.contains("encoding_format"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "embed-model", "--embedding-input", "first input", "second input",
        "--embedding-options", R"({"dimensions":2})", "--api-key", "ollama-embedding-key",
        "--http-headers", R"({"X-Proxy-Token":"ollama-native-embeddings"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_legacy_embeddings_options_to_cli_request)
{
    const std::string response_body{ R"({"embedding":[0.2,-0.1,0.4]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/embeddings");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-legacy-embedding-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-legacy-embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "all-minilm");
        EXPECT_EQ(body.at("prompt"), "text to embed");
        EXPECT_EQ(body.at("keep_alive"), "5m");
        EXPECT_EQ(body.at("options").at("temperature"), 0);
        EXPECT_FALSE(body.contains("input"));
        EXPECT_FALSE(body.contains("encoding_format"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "all-minilm", "--prompt", "text to embed",
        "--embedding-target", "/api/embeddings", "--embedding-options", R"({"keep_alive":"5m","options":{"temperature":0}})",
        "--api-key", "ollama-legacy-embedding-key", "--http-headers", R"({"X-Proxy-Token":"ollama-legacy-embeddings"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_openai_compatible_embeddings_to_cli_request)
{
    const std::string response_body{
        R"({"object":"list","data":[{"object":"embedding","embedding":[0.1,0.2],"index":0},{"object":"embedding","embedding":[0.3,0.4],"index":1}],"model":"embed-model","usage":{"prompt_tokens":4,"total_tokens":4}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/embeddings");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-openai-embedding-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-openai-embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ "first input", "second input" }));
        EXPECT_EQ(body.at("encoding_format"), "float");
        EXPECT_EQ(body.at("dimensions"), 2);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "embed-model", "--embedding-input", "first input", "second input",
        "--embedding-target", "/v1/embeddings", "--embedding-options", R"({"dimensions":2})",
        "--api-key", "ollama-openai-embedding-key", "--http-headers", R"({"X-Proxy-Token":"ollama-openai-embeddings"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_koboldcpp_native_embeddings_options_to_cli_request)
{
    const std::string response_body{
        R"({"object":"list","data":[{"object":"embedding","embedding":[0.1,0.2],"index":0}],"model":"koboldcpp/embed-model","usage":{"prompt_tokens":2,"total_tokens":2}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/extra/embeddings");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer koboldcpp-embedding-key");
        EXPECT_EQ(request["X-Proxy-Token"], "koboldcpp-native-embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("input"), "single embedding input");
        EXPECT_EQ(body.at("model"), "koboldcpp/embed-model");
        EXPECT_EQ(body.at("truncate"), true);
        EXPECT_FALSE(body.contains("encoding_format"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "koboldcpp/embed-model", "--prompt", "single embedding input",
        "--embedding-target", "/api/extra/embeddings", "--embedding-options", R"({"truncate":true})",
        "--api-key", "koboldcpp-embedding-key", "--http-headers", R"({"X-Proxy-Token":"koboldcpp-native-embeddings"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_koboldcpp_ollama_embeddings_options_to_cli_request)
{
    const std::string response_body{
        R"({"model":"koboldcpp/embed-model","embeddings":[[0.1,0.2],[0.3,0.4]],"total_duration":12,"prompt_eval_count":4})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/embed");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer koboldcpp-embedding-key");
        EXPECT_EQ(request["X-Proxy-Token"], "koboldcpp-ollama-embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "koboldcpp/embed-model");
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ "first input", "second input" }));
        EXPECT_EQ(body.at("dimensions"), 2);
        EXPECT_FALSE(body.contains("encoding_format"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "koboldcpp/embed-model", "--embedding-input", "first input", "second input",
        "--embedding-options", R"({"dimensions":2})", "--api-key", "koboldcpp-embedding-key",
        "--http-headers", R"({"X-Proxy-Token":"koboldcpp-ollama-embeddings"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_koboldcpp_openai_base64_embeddings_to_cli_request)
{
    const std::string response_body{
        R"({"object":"list","data":[{"object":"embedding","embedding":"AAAAAA==","index":0},{"object":"embedding","embedding":"AACAPw==","index":1}],"model":"koboldcpp/embed-model","usage":{"prompt_tokens":4,"total_tokens":4}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/embeddings");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer koboldcpp-openai-embedding-key");
        EXPECT_EQ(request["X-Proxy-Token"], "koboldcpp-openai-embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "koboldcpp/embed-model");
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ "first input", "second input" }));
        EXPECT_EQ(body.at("encoding_format"), "base64");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "koboldcpp/embed-model", "--embedding-target", "/v1/embeddings",
        "--embedding-input", "first input", "second input", "--embedding-options", R"({"encoding_format":"base64"})",
        "--api-key", "koboldcpp-openai-embedding-key",
        "--http-headers", R"({"X-Proxy-Token":"koboldcpp-openai-embeddings"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_llama_cpp_embedding_options_to_cli_request)
{
    const std::string response_body{
        R"({"object":"list","data":[{"object":"embedding","embedding":[0.1,0.2],"index":0},{"object":"embedding","embedding":[0.3,0.4],"index":1}],"model":"embed-model","usage":{"prompt_tokens":4,"total_tokens":4}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/embeddings");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-embedding-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ "first input", "second input" }));
        EXPECT_EQ(body.at("encoding_format"), "float");
        EXPECT_EQ(body.at("dimensions"), 2);
        EXPECT_EQ(body.at("user"), "cli-user");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "embed-model", "--embedding-input", "first input", "second input",
        "--embedding-options", R"({"dimensions":2,"user":"cli-user"})", "--api-key", "llama-embedding-key",
        "--http-headers", R"({"X-Proxy-Token":"llama-embeddings"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_llama_cpp_native_embedding_to_cli_request)
{
    const std::string response_body{ R"({"embedding":[0.1,0.2]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/embedding");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-native-embedding-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-native-embedding");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("content"), "text to embed");
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("embd_normalize"), 2);
        EXPECT_FALSE(body.contains("input"));
        EXPECT_FALSE(body.contains("encoding_format"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "embed-model", "--prompt", "text to embed",
        "--embedding-target", "/embedding", "--embedding-options", R"({"embd_normalize":2})",
        "--api-key", "llama-native-embedding-key", "--http-headers", R"({"X-Proxy-Token":"llama-native-embedding"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_llama_cpp_multimodal_embedding_options_to_cli_request)
{
    const nlohmann::json input = nlohmann::json::parse(R"([{"content":[{"type":"image_url","image_url":{"url":"data:image/png;base64,AA=="}},
        {"type":"text","text":"describe this image"},{"type":"input_audio","input_audio":{"data":"AQID"}},
        {"type":"input_video","input_video":{"url":"data:video/mp4;base64,BAUG"}}]}])");
    const std::string embedding_options{ nlohmann::json{ { "input", input } }.dump() };
    const std::string response_body{ R"({"object":"list","model":"vision-embed-model","usage":{"prompt_tokens":1,"total_tokens":1},"data":[{"object":"embedding","index":0,"embedding":[0.1,0.2]}]})" };
    LoopbackHttpServer server{ [&input, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/embeddings");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-multimodal-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-multimodal-embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "vision-embed-model");
        EXPECT_EQ(body.at("encoding_format"), "float");
        EXPECT_EQ(body.at("input"), input);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "vision-embed-model", "--embedding-options", embedding_options,
        "--api-key", "llama-multimodal-key",
        "--http-headers", R"({"X-Proxy-Token":"llama-multimodal-embeddings"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_llama_cpp_non_openai_embeddings_to_cli_request)
{
    const std::string response_body{ R"([{"index":0,"embedding":[[0.1],[0.2]]},{"index":1,"embedding":[[0.3],[0.4]]}])" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/embeddings");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-native-embeddings-key");
        EXPECT_EQ(request["X-Proxy-Token"], "llama-native-embeddings");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "embed-model");
        EXPECT_EQ(body.at("input"), nlohmann::json::array({ "first input", "second input" }));
        EXPECT_EQ(body.at("encoding_format"), "float");
        EXPECT_EQ(body.at("pooling"), "none");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "embeddings", "create", "--backend", "llama-cpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--embedding-target", "/embeddings", "--model", "embed-model", "--embedding-input",
        "first input", "second input", "--embedding-options", R"({"pooling":"none"})", "--api-key", "llama-native-embeddings-key",
        "--http-headers", R"({"X-Proxy-Token":"llama-native-embeddings"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_lmstudio_responses_options_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/responses");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-responses-key");
        EXPECT_EQ(request["X-Proxy-Token"], "responses-cli");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "responses-model");
        EXPECT_EQ(body.at("input"), "hello from CLI");
        EXPECT_EQ(body.at("instructions"), "Answer briefly.");
        EXPECT_EQ(body.at("store"), false);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"id":"resp_cli","object":"response","output":[]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "responses", "create", "--backend", "lm-studio", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "lm-responses-key", "--request-json",
        R"({"model":"responses-model","input":"hello from CLI","instructions":"Answer briefly.","store":false})",
        "--http-headers", R"({"X-Proxy-Token":"responses-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_lmstudio_anthropic_messages_options_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/messages");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request["x-api-key"], "lm-messages-key");
        EXPECT_EQ(request["X-Proxy-Token"], "anthropic-messages");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "claude-local");
        EXPECT_EQ(body.at("max_tokens"), 64);
        EXPECT_EQ(body.at("messages").at(0).at("role"), "user");
        EXPECT_EQ(body.at("messages").at(0).at("content"), "hello from CLI");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"id":"msg_cli","type":"message","role":"assistant","content":[{"type":"text","text":"hello"}],"model":"claude-local","stop_reason":"end_turn"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "messages", "create", "--backend", "lm-studio", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "lm-messages-key",
        "--request-json", R"({"model":"claude-local","max_tokens":64,"messages":[{"role":"user","content":"hello from CLI"}]})",
        "--http-headers", R"({"X-Proxy-Token":"anthropic-messages"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_lmstudio_systemone_options_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/systemone");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-systemone-key");
        EXPECT_EQ(request["X-Proxy-Token"], "systemone-cli");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "decision-model");
        EXPECT_EQ(body.at("state"), "hello");
        EXPECT_EQ(body.at("questions").at("greeting").at("type"), "noul");
        EXPECT_EQ(body.at("questions").at("greeting").at("instructions"), "Is this a greeting?");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"answers":{"greeting":{"answer":true}}})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "systemone", "create", "--backend", "lm-studio", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "lm-systemone-key", "--request-json",
        R"({"model":"decision-model","state":"hello","questions":{"greeting":{"type":"noul","instructions":"Is this a greeting?"}}})",
        "--http-headers", R"({"X-Proxy-Token":"systemone-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_systemone_options_to_cli_request)
{
    const std::string response_body{ R"({"answers":{"urgent":{"type":"noul","noul":0.02}},"usage":{"input_tokens":12,"output_tokens":1}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/systemone");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-systemone-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-systemone-cli");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-systemone-model");
        EXPECT_EQ(body.at("state").at("ticket"), "charged twice");
        EXPECT_EQ(body.at("questions").size(), 1U);
        EXPECT_EQ(body.at("questions").at("urgent").at("type"), "noul");
        EXPECT_FALSE(body.at("joint").get<bool>());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "systemone", "create", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "selected-systemone-model", "--request-json",
        R"({"model":"body-systemone-model","state":{"ticket":"charged twice"},"questions":{"urgent":{"type":"noul","instructions":"Is this urgent?","criteria":{"true":"account locked","false":"normal request"}}},"joint":false,"cache_salt":"systemone-cli-test"})",
        "--api-key", "vllm-systemone-key", "--http-headers", R"({"X-Proxy-Token":"vllm-systemone-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_ollama_systemone_options_to_cli_request)
{
    const nlohmann::json request_body{ { "model", "nimble" }, { "state", { { "ticket", "charged twice" } } },
        { "questions", { { "team", { { "type", "choice" }, { "instructions", "Which team?" },
                { "criteria", { { "billing", "payments" }, { "shipping", "deliveries" } } } } },
            { "urgent", { { "type", "noul" }, { "instructions", "Urgent?" },
                { "criteria", { { "true", "account locked" }, { "false", "normal request" } } } } },
            { "tone", { { "type", "score" }, { "instructions", "How upset?" },
                { "criteria", nlohmann::json::array({ "calm", "annoyed" }) } } } } },
        { "images", nlohmann::json::array({ "YWJj" }) }, { "keep_alive", "5m" } };
    const nlohmann::json response_body{
        { "model", "nimble" },
        { "answers", { { "team", { { "type", "choice" }, { "choice", "billing" },
                { "probabilities", { { "billing", 0.97 }, { "shipping", 0.03 } } }, { "confidence", 0.90 } } },
            { "urgent", { { "type", "noul" }, { "noul", 0.02 } } },
            { "tone", { { "type", "score" }, { "score", 0.6 } } } } },
        { "usage", { { "input_tokens", 24 }, { "output_tokens", 3 } } }
    };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/systemone");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-systemone-cli-key");
        EXPECT_EQ(request["X-Proxy-Token"], "ollama-systemone-cli");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "systemone", "create", "--backend", "ollama", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "ollama-systemone-cli-key", "--request-json", request_body.dump(),
        "--http-headers", R"({"X-Proxy-Token":"ollama-systemone-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(nlohmann::json::parse(cout.str()), response_body);
}

TEST(ExceptionSafeMain, maps_lmstudio_model_load_options_to_cli_request)
{
    const nlohmann::json request_body{ { "model", "catalog/model" }, { "context_length", 8192 }, { "flash_attention", true } };
    LoopbackHttpServer server{ [&request_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/v1/models/load");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-studio-token");
        EXPECT_EQ(request["X-Proxy-Token"], "lm-studio-management");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"type":"llm","instance_id":"catalog/model","load_time_seconds":2.5,"status":"loaded","load_config":{"context_length":8192,"flash_attention":true}})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "load", "--backend", "lm-studio", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model-action-json", request_body.dump(), "--api-key", "lm-studio-token",
        "--http-headers", R"({"X-Proxy-Token":"lm-studio-management"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_lmstudio_openai_model_list_authentication_to_cli_request)
{
    const std::string response_body{ R"({"object":"list","data":[{"id":"publisher/model","object":"model","created":1735689600,"owned_by":"publisher"}]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/models");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-openai-model-list-key");
        EXPECT_EQ(request["X-Proxy-Token"], "openai-model-list");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "openai-list", "--backend", "lm-studio", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "lm-openai-model-list-key",
        "--http-headers", R"({"X-Proxy-Token":"openai-model-list"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_lmstudio_model_show_options_to_encoded_cli_route)
{
    const std::string response_body{ R"({"id":"publisher/model","type":"llm","publisher":"publisher","arch":"llama","compatibility_type":"gguf","quantization":"Q4_K_M","state":"not-loaded","max_context_length":32768})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/v0/models/publisher%2Fmodel");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-model-show-key");
        EXPECT_EQ(request["X-Proxy-Token"], "model-show");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "show", "--backend", "lm-studio", "--model", "publisher/model",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "lm-model-show-key",
        "--http-headers", R"({"X-Proxy-Token":"model-show"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_lmstudio_legacy_model_list_target_to_cli_request)
{
    const std::string response_body{ R"({"object":"list","data":[{"id":"model-a","type":"llm","publisher":"publisher-a","arch":"llama","compatibility_type":"gguf","quantization":"Q4_K_M","state":"not-loaded","max_context_length":32768}]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/v0/models");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-rest-v0-models-key");
        EXPECT_EQ(request["X-Proxy-Token"], "rest-v0-model-list");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "list", "--backend", "lm-studio", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--models-target", "/api/v0/models", "--api-key", "lm-rest-v0-models-key",
        "--http-headers", R"({"X-Proxy-Token":"rest-v0-model-list"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_lmstudio_native_model_list_target_to_cli_request)
{
    const std::string response_body{ R"({"models":[{"type":"llm","publisher":"google","key":"google/gemma-4","display_name":"Gemma 4","quantization":{"name":"Q4_K_M","bits_per_weight":4},"size_bytes":17990911801,"params_string":"26B","loaded_instances":[],"max_context_length":262144,"format":"gguf"}]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/v1/models");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-models-key");
        EXPECT_EQ(request["X-Proxy-Token"], "native-model-list");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "list", "--backend", "lm-studio", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--models-target", "/api/v1/models", "--api-key", "lm-models-key",
        "--http-headers", R"({"X-Proxy-Token":"native-model-list"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_lmstudio_decisions_options_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/decisions");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-decisions-key");
        EXPECT_EQ(request["X-Proxy-Token"], "decision-cli");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-decision-model");
        EXPECT_EQ(body.at("input"), "I was charged twice.");
        EXPECT_EQ(body.at("questions").at(0).at("type"), "predicate");
        EXPECT_EQ(body.at("questions").at(0).at("name"), "angry");
        EXPECT_EQ(body.at("questions").at(0).at("instructions"), "Is the customer angry?");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"model":"selected-decision-model","answers":[{"type":"predicate","name":"angry","probability":0.98}],"usage":{}})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "decisions", "create", "--backend", "lm-studio",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "lm-decisions-key",
        "--model", "selected-decision-model", "--request-json",
        R"({"model":"original-decision-model","input":"I was charged twice.","questions":[{"type":"predicate","name":"angry","instructions":"Is the customer angry?"}]})",
        "--http-headers", R"({"X-Proxy-Token":"decision-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_decisions_options_to_cli_request)
{
    const std::string response_body{ R"({"id":"decision-1","model":"selected-decision-model","answers":[{"type":"predicate","name":"damaged","value":true},{"type":"choice","name":"team","value":"returns"},{"type":"score","value":0.8}],"usage":{"input_tokens":24,"output_tokens":3}})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/decisions");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-decisions-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-decisions-cli");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "selected-decision-model");
        EXPECT_EQ(body.at("input"), "The package arrived broken.");
        EXPECT_EQ(body.at("questions").size(), 3U);
        EXPECT_EQ(body.at("questions").at(0).at("type"), "predicate");
        EXPECT_EQ(body.at("questions").at(1).at("choices").size(), 2U);
        EXPECT_EQ(body.at("questions").at(2).at("levels").size(), 2U);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "decisions", "create", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model", "selected-decision-model", "--request-json",
        R"({"model":"body-decision-model","input":"The package arrived broken.","questions":[{"type":"predicate","name":"damaged","instructions":"Is the item damaged?"},{"type":"choice","name":"team","instructions":"Which team?","choices":[{"value":"returns"},{"value":"billing"}]},{"type":"score","instructions":"How severe?","levels":[{"label":"minor"},{"label":"major"}]}]})",
        "--api-key", "vllm-decisions-key", "--http-headers", R"({"X-Proxy-Token":"vllm-decisions-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_lmstudio_model_unload_options_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/v1/models/unload");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-studio-token");
        EXPECT_EQ(request["X-Proxy-Token"], "lm-studio-management");
        EXPECT_EQ(nlohmann::json::parse(request.body()), (nlohmann::json{ { "instance_id", "instance-1" } }));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"instance_id":"instance-1"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "unload", "--backend", "lm-studio", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model-action-json", R"({"instance_id":"instance-1"})", "--api-key", "lm-studio-token",
        "--http-headers", R"({"X-Proxy-Token":"lm-studio-management"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_lmstudio_model_download_options_to_cli_request)
{
    const nlohmann::json request_body{ { "model", "catalog/model" }, { "quantization", "Q4_K_M" } };
    LoopbackHttpServer server{ [&request_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/v1/models/download");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-studio-token");
        EXPECT_EQ(request["X-Proxy-Token"], "lm-studio-management");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"job_id":"job-1","status":"downloading","total_size_bytes":1200,"started_at":"2025-10-03T15:33:23.496Z"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "download", "--backend", "lm-studio", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model-action-json", request_body.dump(), "--api-key", "lm-studio-token",
        "--http-headers", R"({"X-Proxy-Token":"lm-studio-management"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_lmstudio_download_status_options_to_encoded_cli_route)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/api/v1/models/download/status/job%2Fpart");
        EXPECT_EQ(request.body(), "");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer lm-download-token");
        EXPECT_EQ(request["X-Proxy-Token"], "lm-download-status");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"job_id":"job/part","status":"completed","total_size_bytes":1200,"downloaded_bytes":1200,"completed_at":"2025-10-03T15:43:12.102Z"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "download-status", "--backend", "lm-studio", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--model-action-json", R"({"job_id":"job/part"})", "--api-key", "lm-download-token",
        "--http-headers", R"({"X-Proxy-Token":"lm-download-status"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, applies_ollama_model_info_options_to_cli_request)
{
    const std::string response_body{
        R"({"capabilities":["completion"],"details":{"format":"gguf"},"model_info":{"general.architecture":"gemma4"},"template":"{{ .Prompt }}"})" };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/proxy/ollama/show");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer ollama-model-info-key");
        EXPECT_EQ(request["X-Proxy-Token"], "model-info");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("model"), "gemma4");
        EXPECT_EQ(body.at("verbose"), true);
        EXPECT_EQ(body.at("all_manifests"), true);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "show", "--backend", "ollama", "--model", "gemma4",
        "--ollama-model-info-target", "/proxy/ollama/show", "--ollama-model-info-json", R"({"verbose":true,"all_manifests":true})",
        "--api-key", "ollama-model-info-key",
        "--http-headers", R"({"X-Proxy-Token":"model-info"})", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
}

TEST(ExceptionSafeMain, lists_vllm_lora_models_through_cli_request)
{
    const std::string response_body{ R"({"object":"list","data":[{"id":"base-model"},{"id":"sql-adapter"}]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/models");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-lora-list");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-lora-list");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "loras", "list", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "vllm-lora-list", "--http-headers", R"({"X-Proxy-Token":"vllm-lora-list"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_vllm_lora_mutation_options_to_cli_requests)
{
    struct TestCase
    {
        std::string action;
        std::string input_json;
        boost::beast::http::verb expected_method;
        std::string expected_target;
        std::string expected_body;
        std::string response_body;
    };
    const std::vector<TestCase> test_cases{
        { "load", R"({"lora_name":"sql-adapter","lora_path":"/models/sql","load_inplace":true,"is_3d_lora_weight":false})",
            boost::beast::http::verb::post, "/v1/load_lora_adapter",
            R"({"lora_name":"sql-adapter","lora_path":"/models/sql","load_inplace":true,"is_3d_lora_weight":false})",
            "Success: LoRA adapter added" },
        { "unload", R"({"lora_name":"sql-adapter"})", boost::beast::http::verb::post, "/v1/unload_lora_adapter",
            R"({"lora_name":"sql-adapter"})", "Success: LoRA adapter removed" },
        { "sagemaker-load", R"({"lora_name":"sql adapter","lora_path":"/models/sql","load_inplace":true,"is_3d_lora_weight":false})",
            boost::beast::http::verb::post, "/adapters",
            R"({"name":"sql adapter","src":"/models/sql","load_inplace":true,"is_3d_lora_weight":false})",
            "Success: adapter loaded" },
        { "sagemaker-unload", R"({"lora_name":"adapter/name"})", boost::beast::http::verb::delete_, "/adapters/adapter%2Fname", "",
            "Success: adapter unloaded" }
    };

    for (const TestCase& test_case : test_cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.expected_method) << test_case.action;
            EXPECT_EQ(request.target(), test_case.expected_target) << test_case.action;
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-lora-cli") << test_case.action;
            EXPECT_EQ(request["X-Proxy-Token"], "vllm-lora-cli") << test_case.action;
            if (test_case.expected_body.empty())
            {
                EXPECT_TRUE(request.body().empty()) << test_case.action;
                EXPECT_TRUE(request[boost::beast::http::field::content_type].empty()) << test_case.action;
            }
            else
            {
                EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json") << test_case.action;
                EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.expected_body)) << test_case.action;
            }
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.body() = test_case.response_body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "loras", test_case.action, "--backend", "vllm", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--model-action-json", test_case.input_json, "--api-key", "vllm-lora-cli",
            "--http-headers", R"({"X-Proxy-Token":"vllm-lora-cli"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_llama_cpp_lora_list_and_set_cli_requests)
{
    struct TestCase
    {
        std::string action;
        std::string model;
        std::string request_json;
        boost::beast::http::verb expected_method;
        std::string expected_target;
        std::string expected_body;
        std::string response_body;
    };
    const std::vector<TestCase> test_cases{
        { "list", "catalog/model with space", "", boost::beast::http::verb::get,
            "/lora-adapters?model=catalog/model+with+space", "",
            R"([{"id":0,"path":"adapters/math.gguf","scale":0.5,"task_name":"math"}])" },
        { "set", "", R"([{"id":0,"scale":0.35},{"id":1,"scale":0}])", boost::beast::http::verb::post,
            "/lora-adapters", R"([{"id":0,"scale":0.35},{"id":1,"scale":0}])", R"({"success":true})" }
    };

    for (const TestCase& test_case : test_cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.expected_method) << test_case.action;
            EXPECT_EQ(request.target(), test_case.expected_target) << test_case.action;
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer llama-lora-cli") << test_case.action;
            EXPECT_EQ(request["X-Proxy-Token"], "llama-lora-cli") << test_case.action;
            EXPECT_EQ(request.body(), test_case.expected_body) << test_case.action;
            if (test_case.expected_method == boost::beast::http::verb::post)
                EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json") << test_case.action;
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        std::vector<std::string> arguments{ "Hermit.exe", "loras", test_case.action, "--backend", "llama-cpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "llama-lora-cli",
            "--http-headers", R"({"X-Proxy-Token":"llama-lora-cli"})", "--logging-file", "" };
        if (!test_case.model.empty()) arguments.insert(arguments.end() - 2, { "--model", test_case.model });
        if (!test_case.request_json.empty()) arguments.insert(arguments.end() - 2, { "--request-json", test_case.request_json });
        CommandLineArgs args{ arguments };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        EXPECT_EQ(cout.str(), test_case.response_body + "\n") << test_case.action;
    }
}

TEST(ExceptionSafeMain, maps_koboldcpp_config_reload_options_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/admin/reload_config");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer admin-password");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-admin");
        EXPECT_EQ(nlohmann::json::parse(request.body()),
            nlohmann::json::parse(R"({"filename":"models/chat.kcpps","baseconfig":"base.kcpps"})"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"success":true})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "models", "reload-config", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--koboldcpp-config-filename", "models/chat.kcpps", "--model-action-json",
        R"({"baseconfig":"base.kcpps"})", "--api-key", "admin-password", "--http-headers", R"({"X-Proxy-Token":"kobold-admin"})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_koboldcpp_admin_options_to_cli_requests)
{
    struct TestCase
    {
        std::string command;
        std::string action;
        std::string expected_target;
        boost::beast::http::verb expected_method;
        std::string request_body;
    };
    const std::vector<TestCase> test_cases{
        { "models", "admin-list", "/api/admin/list_options", boost::beast::http::verb::get, "" },
        { "admin-state", "check", "/api/admin/check_state", boost::beast::http::verb::post, "" },
        { "admin-state", "save", "/api/admin/save_state", boost::beast::http::verb::post, R"({"slot":2})" },
        { "admin-state", "load", "/api/admin/load_state", boost::beast::http::verb::post, R"({"slot":3})" },
        { "admin-state", "clear", "/api/admin/clear_state", boost::beast::http::verb::post, "" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&test_cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, test_cases.size());
        const TestCase& test_case{ test_cases[request_index++] };
        EXPECT_EQ(request.method(), test_case.expected_method);
        EXPECT_EQ(request.target(), test_case.expected_target);
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer admin-password");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-admin");
        if (test_case.request_body.empty())
        {
            EXPECT_TRUE(request.body().empty());
        }
        else
        {
            EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.request_body));
        }
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = test_case.command == "models" ? R"(["model.kcpps"])" : R"({"success":true})";
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : test_cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", test_case.command, test_case.action, "--backend", "koboldcpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "admin-password",
            "--http-headers", R"({"X-Proxy-Token":"kobold-admin"})" };
        if (!test_case.request_body.empty())
        {
            arguments.emplace_back("--request-json");
            arguments.push_back(test_case.request_body);
        }
        arguments.emplace_back("--logging-file");
        arguments.emplace_back("");
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        expected_output += test_case.command == "models" ? "[\"model.kcpps\"]\n" : "{\"success\":true}\n";
    }
    server.Finish();
    EXPECT_EQ(request_index, test_cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, shuts_down_koboldcpp_server_through_cli)
{
    struct Case
    {
        std::string response_body;
        int expected_exit_code;
    };
    const std::vector<Case> cases{
        { R"({"success":true})", 0 },
        { R"({"success":false})", 1 }
    };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::post);
            EXPECT_EQ(request.target(), "/api/extra/shutdown");
            EXPECT_TRUE(request.body().empty());
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
            EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = test_case.response_body;
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "server", "shutdown", "--backend", "koboldcpp",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--logging-file", "" };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), test_case.expected_exit_code);
        server.Finish();
    }
    EXPECT_EQ(cout.str(), R"({"success":true})" "\n");
}

TEST(ExceptionSafeMain, sends_koboldcpp_grammar_schema_options_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/api/extra/json_to_grammar");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer grammar-password");
        EXPECT_EQ(request["X-Proxy-Token"], "kobold-grammar");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(
            R"({"schema":{"type":"object","properties":{"answer":{"type":"string"}}}})"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"grammar":"root ::= \"ok\""})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "grammar", "convert", "--backend", "koboldcpp", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--koboldcpp-json-to-grammar",
        R"({"schema":{"type":"object","properties":{"answer":{"type":"string"}}}})", "--api-key", "grammar-password",
        "--http-headers", R"({"X-Proxy-Token":"kobold-grammar"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), R"({"grammar":"root ::= \"ok\""})" "\n");
}

TEST(ExceptionSafeMain, maps_vllm_wake_up_tags_to_repeated_query_parameters)
{
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/wake_up?tags=weights&tags=kv_cache");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"status":"awake","tags":["weights","kv_cache"]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "wake-up", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-wake-up-tags", "weights", "kv_cache", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
}

TEST(ExceptionSafeMain, sends_api_key_for_vllm_protected_server_action)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/fault_tolerance/status");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer server-token");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-server-proxy");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"schema_version":1,"total_engines":1,"engines":[{"id":0,"status":"healthy"}]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "fault-tolerance-status", "--backend", "vllm", "--api-key", "server-token",
        "--http-headers", R"({"X-Proxy-Token":"vllm-server-proxy"})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_server_inspection_actions_to_cli_requests)
{
    struct TestCase
    {
        std::string action;
        std::string path;
        std::string response_body;
        std::string content_type;
    };
    const std::vector<TestCase> cases{
        { "version", "/version", R"({"version":"0.12.0"})", "application/json" },
        { "load", "/load", R"({"server_load":17})", "application/json" },
        { "metrics", "/metrics", "# HELP vllm:num_requests_running Number of running requests.\n# TYPE vllm:num_requests_running gauge\nvllm:num_requests_running 0\n", "text/plain; version=0.0.4; charset=utf-8" },
        { "info", "/server_info?config_format=json", R"({"vllm_config":{"model":"test-model"},"vllm_env":{},"system_env":{}})", "application/json" },
        { "kv-event-sources", "/kv_event_sources", R"({"0":{"publisher":"zmq","topic":"kv-events"}})", "application/json" },
        { "tokenizer-info", "/tokenizer_info", R"({"tokenizer_class":"Qwen2Tokenizer","model_max_length":32768})", "application/json" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case = cases[request_index++];
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), test_case.path);
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-server-inspection");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, test_case.content_type);
        response.body() = test_case.response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        CommandLineArgs args{ "Hermit.exe", "server", test_case.action, "--backend", "vllm", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"vllm-server-inspection"})", "--logging-file", "" };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        expected_output.append(test_case.response_body).push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, maps_vllm_server_lifecycle_status_actions_to_cli_requests)
{
    struct TestCase
    {
        std::string action;
        boost::beast::http::verb method;
        std::string path;
        std::string response_body;
    };
    const std::vector<TestCase> cases{
        { "resume", boost::beast::http::verb::post, "/resume", R"({"status":"resumed"})" },
        { "is-paused", boost::beast::http::verb::get, "/is_paused", R"({"is_paused":false})" },
        { "weight-info", boost::beast::http::verb::get, "/weight_info", R"({"weight_version":"policy-42","metadata":{"source":"test"}})" },
        { "is-sleeping", boost::beast::http::verb::get, "/is_sleeping", R"({"is_sleeping":true})" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case = cases[request_index++];
        EXPECT_EQ(request.method(), test_case.method);
        EXPECT_EQ(request.target(), test_case.path);
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-server-lifecycle");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = test_case.response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        CommandLineArgs args{ "Hermit.exe", "server", test_case.action, "--backend", "vllm", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"vllm-server-lifecycle"})", "--logging-file", "" };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        expected_output.append(test_case.response_body).push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, maps_vllm_abort_and_profiler_stop_to_cli_requests)
{
    struct TestCase
    {
        std::string action;
        std::string path;
        std::string request_body;
    };
    const std::vector<TestCase> cases{
        { "abort-requests", "/abort_requests", R"({"request_ids":["request-17","request-18"]})" },
        { "stop-profile", "/stop_profile", "" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case = cases[request_index++];
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), test_case.path);
        EXPECT_EQ(request.body(), test_case.request_body);
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-abort-profiler");
        EXPECT_FALSE(request[boost::beast::http::field::authorization].size());
        if (!test_case.request_body.empty())
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        return LoopbackHttpServer::Response{ boost::beast::http::status::ok, 11 };
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    for (const TestCase& test_case : cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "server", test_case.action, "--backend", "vllm",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-headers",
            R"({"X-Proxy-Token":"vllm-abort-profiler"})" };
        if (test_case.action == "abort-requests")
            arguments.insert(arguments.end(), { "--vllm-server-abort-request-ids", "request-17", "request-18" });
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), "\n\n");
}

TEST(ExceptionSafeMain, maps_vllm_fault_tolerance_apply_to_protected_cli_request)
{
    const nlohmann::json request_body{ { "instruction", "retry" }, { "params", { { "abort", true } } },
        { "request_id", "recovery-request-42" } };
    const nlohmann::json response_body{ { "message", "Recovery instruction accepted" },
        { "request_id", "recovery-request-42" } };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/fault_tolerance/apply");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-recovery-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-recovery-proxy");
        EXPECT_EQ(nlohmann::json::parse(request.body()), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::accepted, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "fault-tolerance-apply", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "vllm-recovery-key", "--http-headers",
        R"({"X-Proxy-Token":"vllm-recovery-proxy"})", "--request-json", request_body.dump(), "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body.dump() + "\n");
}

TEST(ExceptionSafeMain, maps_vllm_omni_stage_controls_to_protected_cli_requests)
{
    struct TestCase
    {
        std::string action;
        std::string path;
        nlohmann::json request_body;
        std::string response_body;
    };
    const std::vector<TestCase> cases{
        { "omni-sleep", "/v1/omni/sleep", nlohmann::json::parse(R"({"stage_ids":[0,1],"level":2})"),
            R"([{"task_id":"sleep-0","status":"SUCCESS","stage_id":0,"rank":0,"freed_bytes":1024,"metadata":{}},{"task_id":"sleep-1","status":"SUCCESS","stage_id":1,"rank":0,"freed_bytes":2048,"metadata":{"device":"cuda"}}])" },
        { "omni-wake-up", "/v1/omni/wakeup", nlohmann::json::parse(R"({"stage_ids":[0]})"),
            R"([{"task_id":"wake-0","status":"SUCCESS","stage_id":0,"rank":1,"freed_bytes":0,"metadata":{}}])" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case = cases[request_index++];
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), test_case.path);
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-omni-key");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-omni-control");
        EXPECT_EQ(nlohmann::json::parse(request.body()), test_case.request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = test_case.response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        CommandLineArgs args{ "Hermit.exe", "server", test_case.action, "--backend", "vllm", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--api-key", "vllm-omni-key", "--http-headers",
            R"({"X-Proxy-Token":"vllm-omni-control"})", "--request-json", test_case.request_body.dump(), "--logging-file", "" };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        expected_output.append(test_case.response_body).push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, maps_vllm_sagemaker_and_scaling_status_actions_to_cli_requests)
{
    struct TestCase
    {
        std::string action;
        boost::beast::http::verb method;
        std::string path;
        std::string request_body;
        std::string response_body;
    };
    const std::vector<TestCase> cases{
        { "ping", boost::beast::http::verb::get, "/ping", "", "" },
        { "ping", boost::beast::http::verb::post, "/ping", "", "" },
        { "invocations", boost::beast::http::verb::post, "/invocations", R"({"inputs":"hello","parameters":{"max_new_tokens":8}})", R"({"generated_text":"hello world"})" },
        { "is-scaling-elastic-ep", boost::beast::http::verb::post, "/is_scaling_elastic_ep", "",
            R"({"is_scaling_elastic_ep":false,"phase":"idle","epoch":null,"error":null,"requested_data_parallel_size":null})" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case = cases[request_index++];
        EXPECT_EQ(request.method(), test_case.method);
        EXPECT_EQ(request.target(), test_case.path);
        EXPECT_EQ(request.body(), test_case.request_body);
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-sagemaker-scaling");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        if (!test_case.response_body.empty())
            response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = test_case.response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "server", test_case.action, "--backend", "vllm",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-headers",
            R"({"X-Proxy-Token":"vllm-sagemaker-scaling"})" };
        if (test_case.action == "ping")
            arguments.insert(arguments.end(), { "--http-method", test_case.method == boost::beast::http::verb::post ? "POST" : "GET" });
        if (!test_case.request_body.empty())
            arguments.insert(arguments.end(), { "--request-json", test_case.request_body });
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        expected_output.append(test_case.response_body).push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, maps_vllm_checkpoint_and_model_cache_actions_to_cli_requests)
{
    struct TestCase
    {
        std::string action;
        boost::beast::http::verb method;
        std::string path;
        boost::beast::http::status status;
        std::string response_body;
    };
    const std::vector<TestCase> cases{
        { "checkpoint-status", boost::beast::http::verb::get, "/checkpoint/status",
            boost::beast::http::status::service_unavailable, R"({"state":"PREPARING"})" },
        { "checkpoint-status", boost::beast::http::verb::get, "/checkpoint/status",
            boost::beast::http::status::internal_server_error, R"({"state":"FAILED","error":"checkpoint failed"})" },
        { "checkpoint-restore", boost::beast::http::verb::post, "/checkpoint/restore",
            boost::beast::http::status::ok, R"({"state":"RESTORING"})" },
        { "reset-mm-cache", boost::beast::http::verb::post, "/reset_mm_cache",
            boost::beast::http::status::ok, "" },
        { "reset-encoder-cache", boost::beast::http::verb::post, "/reset_encoder_cache",
            boost::beast::http::status::ok, "" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case = cases[request_index++];
        EXPECT_EQ(request.method(), test_case.method);
        EXPECT_EQ(request.target(), test_case.path);
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-checkpoint-cache");
        LoopbackHttpServer::Response response{ test_case.status, 11 };
        if (!test_case.response_body.empty())
            response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = test_case.response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        CommandLineArgs args{ "Hermit.exe", "server", test_case.action, "--backend", "vllm", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--http-headers", R"({"X-Proxy-Token":"vllm-checkpoint-cache"})", "--logging-file", "" };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        expected_output.append(test_case.response_body).push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, maps_vllm_weight_transfer_lifecycle_actions_to_cli_requests)
{
    struct TestCase
    {
        std::string command;
        std::string route;
        std::string body;
        std::string response_body;
    };
    const std::vector<TestCase> cases{
        { "start-weight-update", "/start_weight_update", "", R"({"message":"Weight update started"})" },
        { "start-draft-weight-update", "/start_draft_weight_update", "", R"({"message":"Draft weight update started"})" },
        { "finish-weight-update", "/finish_weight_update", R"({"weight_version":"policy-42"})",
            R"({"message":"Weight update finished"})" },
        { "shutdown-weight-transfer", "/shutdown_weight_transfer_engine", "", R"({"message":"Weight transfer shut down"})" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case{ cases[request_index++] };
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), test_case.route);
        EXPECT_EQ(request.body(), test_case.body);
        EXPECT_EQ(request["X-Proxy-Token"], "weight-transfer-cli");
        if (!test_case.body.empty())
            EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = test_case.response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        std::vector<std::string> arguments{ "Hermit.exe", "server", test_case.command, "--backend", "vllm",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--http-headers",
            R"({"X-Proxy-Token":"weight-transfer-cli"})" };
        if (!test_case.body.empty())
            arguments.insert(arguments.end(), { "--vllm-server-weight-transfer-options", test_case.body });
        arguments.insert(arguments.end(), { "--logging-file", "" });
        CommandLineArgs args{ arguments };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.command;
        expected_output.append(test_case.response_body).push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, maps_vllm_weight_transfer_options_to_action_body)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/update_weights");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(R"({"update_info":{"version":"policy-42"}})"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"message":"Weights updated"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "update-weights", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-weight-transfer-options",
        R"({"update_info":{"version":"policy-42"}})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_weight_transfer_initialization_and_version_to_cli_requests)
{
    struct TestCase
    {
        std::string action;
        std::string path;
        std::string request_body;
        std::string response_body;
    };
    const std::vector<TestCase> cases{
        { "init-weight-transfer", "/init_weight_transfer_engine", R"({"init_info":{"backend":"ipc","packed":false}})",
            R"({"message":"Weight transfer initialized"})" },
        { "set-weight-version", "/update_weight_version", R"({"new_version":"policy-42"})",
            R"({"success":true,"new_version":"policy-42"})" }
    };
    std::size_t request_index{};
    LoopbackHttpServer server{ [&cases, &request_index](const LoopbackHttpServer::Request& request)
    {
        EXPECT_LT(request_index, cases.size());
        if (request_index >= cases.size())
            return LoopbackHttpServer::Response{ boost::beast::http::status::internal_server_error, 11 };
        const TestCase& test_case = cases[request_index++];
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), test_case.path);
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request["X-Proxy-Token"], "vllm-weight-transfer-options");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(test_case.request_body));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = test_case.response_body;
        return response;
    } };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    std::string expected_output;
    for (const TestCase& test_case : cases)
    {
        CommandLineArgs args{ "Hermit.exe", "server", test_case.action, "--backend", "vllm", "--backend-host", "127.0.0.1",
            "--backend-port", server.port(), "--vllm-server-weight-transfer-options", test_case.request_body,
            "--http-headers", R"({"X-Proxy-Token":"vllm-weight-transfer-options"})", "--logging-file", "" };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        expected_output.append(test_case.response_body).push_back('\n');
    }
    server.Finish();
    EXPECT_EQ(request_index, cases.size());
    EXPECT_EQ(cout.str(), expected_output);
}

TEST(ExceptionSafeMain, maps_vllm_readiness_timeout_to_health_query)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/health_generate?timeout_s=12.5");
        EXPECT_EQ(request["X-Proxy-Token"], "readiness-proxy");
        EXPECT_TRUE(request.body().empty());
        return LoopbackHttpServer::Response{ boost::beast::http::status::ok, 11 };
    } };
    CommandLineArgs args{ "Hermit.exe", "health", "ready", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-health-timeout-seconds", "12.5", "--http-headers",
        R"({"X-Proxy-Token":"readiness-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_liveness_check_to_cli_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/health");
        EXPECT_TRUE(request.body().empty());
        EXPECT_EQ(request["X-Proxy-Token"], "liveness-proxy");
        EXPECT_TRUE(request[boost::beast::http::field::authorization].empty());
        return LoopbackHttpServer::Response{ boost::beast::http::status::ok, 11 };
    } };
    CommandLineArgs args{ "Hermit.exe", "health", "check", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--http-headers",
        R"({"X-Proxy-Token":"liveness-proxy"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), "\n");
}

TEST(ExceptionSafeMain, maps_vllm_omni_run_stage_to_cli_request)
{
    const std::string response_body{ R"({"stage_input":{"hidden_states":[0.1,0.2]},"replica_id":1})" };
    const std::string request_body{ R"({"stage_input":{"prompt_token_ids":[1,2]},"replica_id":1})" };
    LoopbackHttpServer server{ [&request_body, &response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/run");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer vllm-omni-run-key");
        EXPECT_EQ(request["X-Request-ID"], "stage-0-cli");
        EXPECT_EQ(request.body(), request_body);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "run", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--request-json", request_body, "--api-key", "vllm-omni-run-key",
        "--http-headers", R"({"X-Request-ID":"stage-0-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(cout.str(), response_body + "\n");
}

TEST(ExceptionSafeMain, maps_vllm_cache_reset_flags_to_query_parameters)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/reset_prefix_cache?reset_running_requests=true&reset_external=true");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"success":true})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "reset-prefix-cache", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-reset-running-requests", "--vllm-server-reset-external-cache",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_checkpoint_mode_to_prepare_query)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/checkpoint/prepare?mode=abort");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"state":"PREPARING"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "checkpoint-prepare", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-checkpoint-mode", "abort", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_profile_options_to_start_profile_body)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/start_profile");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()), nlohmann::json::parse(R"({"profiler_kwargs":{"with_stack":true}})"));
        return LoopbackHttpServer::Response{ boost::beast::http::status::ok, 11 };
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "start-profile", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-profile-options", R"({"profiler_kwargs":{"with_stack":true}})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_elastic_ep_options_to_scale_body)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/scale_elastic_ep");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()),
            nlohmann::json::parse(R"({"new_data_parallel_size":4,"drain_timeout":90})"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"message":"Scaled to 4 data parallel engines"})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "scale-elastic-ep", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-elastic-ep-options",
        R"({"new_data_parallel_size":4,"drain_timeout":90})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_weight_checker_options_to_checksum_contract)
{
    const std::string digest(64, 'a');
    LoopbackHttpServer server{ [&digest](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/weight_checker");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body.at("action"), "checksum");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = nlohmann::json{ { "checksums", { { "tensor", digest } } } }.dump();
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "weight-checker", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-weight-checker-options", R"({"action":"checksum"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_collective_rpc_options_to_worker_request)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/collective_rpc");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        const nlohmann::json body = nlohmann::json::parse(request.body());
        EXPECT_EQ(body, nlohmann::json::parse(
            R"({"method":"get_cache_block_count","args":[7,true,null,{"name":"x"}],"kwargs":{"count":3,"enabled":true,"nested":{"ready":true}},"timeout":5})"));
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"results":[12,12]})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "collective-rpc", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-collective-rpc-options",
        R"({"method":"get_cache_block_count","args":[7,true,null,{"name":"x"}],"kwargs":{"count":3,"enabled":true,"nested":{"ready":true}},"timeout":5})",
        "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_abort_token_request_ids_and_api_key)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/inference/v1/abort_requests");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer abort-token");
        EXPECT_EQ(request[boost::beast::http::field::content_type], "application/json");
        EXPECT_EQ(nlohmann::json::parse(request.body()),
            nlohmann::json::parse(R"({"request_ids":["generate-tokens-42","generate-tokens-43"]})"));
        return LoopbackHttpServer::Response{ boost::beast::http::status::ok, 11 };
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "abort-token-requests", "--backend", "vllm", "--api-key", "abort-token",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--vllm-server-abort-request-ids",
        "generate-tokens-42", "generate-tokens-43", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_world_size_boolean_to_include_dp_query)
{
    LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/get_world_size?include_dp=false");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = R"({"world_size":4})";
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "server", "world-size", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--vllm-server-world-size-include-data-parallelism", "false", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
}

TEST(ExceptionSafeMain, maps_vllm_pause_sleep_and_cache_release_options_to_queries)
{
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        if (request.target() == "/pause?mode=keep") response.body() = R"({"status":"paused"})";
        else if (request.target() == "/sleep?level=2&mode=wait&reset_connector=false")
            response.body() = R"({"status":"sleeping","level":2})";
        else if (request.target() == "/release_kv_cache_memory?reset_connector=false")
            response.body() = R"({"status":"kv_cache_released"})";
        else ADD_FAILURE() << "unexpected vLLM server control target: " << request.target();
        return response;
    } };
    const std::string host{ "127.0.0.1" };
    const std::string port{ server.port() };
    CommandLineArgs pause_args{ "Hermit.exe", "server", "pause", "--backend", "vllm", "--backend-host", host,
        "--backend-port", port, "--vllm-server-pause-mode", "keep", "--logging-file", "" };
    CommandLineArgs sleep_args{ "Hermit.exe", "server", "sleep", "--backend", "vllm", "--backend-host", host,
        "--backend-port", port, "--vllm-server-sleep-level", "2", "--vllm-server-sleep-mode", "wait",
        "--vllm-server-sleep-reset-connector", "false", "--logging-file", "" };
    CommandLineArgs release_args{ "Hermit.exe", "server", "release-kv-cache", "--backend", "vllm", "--backend-host", host,
        "--backend-port", port, "--vllm-server-sleep-reset-connector", "false", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(pause_args.argc(), pause_args.argv()), 0);
    EXPECT_EQ(hermit::ExceptionSafeMain(sleep_args.argc(), sleep_args.argv()), 0);
    EXPECT_EQ(hermit::ExceptionSafeMain(release_args.argc(), release_args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 3U);
}

TEST(ExceptionSafeMain, applies_vllm_video_content_output_extension_rules)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-video-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };

    std::string mp4_bytes(12U, 'x');
    mp4_bytes.replace(4U, 4U, "ftyp");
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &mp4_bytes](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/videos/video-123/content");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer video-content-key");
        EXPECT_EQ(request["X-Proxy-Token"], "video-content");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "video/mp4");
        response.body() = mp4_bytes;
        return response;
    } };
    const auto make_args = [&server, &output_root](std::string output_file)
    {
        return CommandLineArgs{ "Hermit.exe", "videos", "content", "--backend", "vllm", "--video-id", "video-123",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "video-content-key",
        "--http-headers", R"({"X-Proxy-Token":"video-content"})", "--path-base", output_root.string(),
        "--logging-file", "", "--output-file", std::move(output_file) };
    };
    CommandLineArgs args{ make_args("downloads/clip") };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    const std::filesystem::path video_path{ output_root / "downloads" / "clip.mp4" };
    std::ifstream video{ video_path, std::ios::binary };
    ASSERT_TRUE(video.is_open()) << video_path;
    const std::string written_bytes{ std::istreambuf_iterator<char>{ video }, std::istreambuf_iterator<char>{} };
    EXPECT_EQ(written_bytes, mp4_bytes);

    CommandLineArgs custom_suffix_args{ make_args("downloads/custom.wav") };
    EXPECT_EQ(hermit::ExceptionSafeMain(custom_suffix_args.argc(), custom_suffix_args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 2U);
    const std::filesystem::path custom_suffix_path{ output_root / "downloads" / "custom.wav" };
    std::ifstream custom_suffix_file{ custom_suffix_path, std::ios::binary };
    ASSERT_TRUE(custom_suffix_file.is_open()) << custom_suffix_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ custom_suffix_file }, std::istreambuf_iterator<char>{} }), mp4_bytes);

    server.Finish();
    EXPECT_EQ(request_count, 2U);
}

TEST(ExceptionSafeMain, saves_vllm_video_lidar_content_as_npz)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-video-lidar-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    const std::string npz_bytes{ "PK\x03\x04NPZ", 7 };
    LoopbackHttpServer server{ [&npz_bytes](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/videos/video-lidar/content?variant=lidar");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer video-lidar-key");
        EXPECT_EQ(request["X-Proxy-Token"], "video-lidar");
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/octet-stream");
        response.body() = npz_bytes;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "videos", "content", "--backend", "vllm", "--video-id", "video-lidar",
        "--video-variant", "lidar", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--api-key", "video-lidar-key", "--http-headers", R"({"X-Proxy-Token":"video-lidar"})",
        "--path-base", output_root.string(), "--output-file", "downloads/points", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };
    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    std::ifstream output{ output_root / "downloads" / "points.npz", std::ios::binary };
    ASSERT_TRUE(output.is_open());
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), npz_bytes);
}

TEST(ExceptionSafeMain, maps_vllm_video_job_id_to_show_and_delete_requests)
{
    struct Case
    {
        std::string action;
        std::string response;
    };
    const std::vector<Case> cases{
        { "show", R"({"id":"video/123","status":"in_progress"})" },
        { "delete", "" }
    };
    for (const Case& test_case : cases)
    {
        LoopbackHttpServer server{ [&test_case](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), test_case.action == "show"
                ? boost::beast::http::verb::get : boost::beast::http::verb::delete_);
            EXPECT_EQ(request.target(), "/v1/videos/video%2F123");
            EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer video-job-cli-key");
            EXPECT_EQ(request["X-Proxy-Token"], "video-job-cli");
            EXPECT_TRUE(request.body().empty());
            LoopbackHttpServer::Response response{ test_case.action == "delete"
                ? boost::beast::http::status::no_content : boost::beast::http::status::ok, 11 };
            if (test_case.action == "show")
            {
                response.set(boost::beast::http::field::content_type, "application/json");
                response.body() = test_case.response;
            }
            return response;
        } };
        CommandLineArgs args{ "Hermit.exe", "videos", test_case.action, "--backend", "vllm", "--video-id", "video/123",
            "--backend-host", "127.0.0.1", "--backend-port", server.port(), "--api-key", "video-job-cli-key",
            "--http-headers", R"({"X-Proxy-Token":"video-job-cli"})", "--logging-file", "" };
        const ScopedOstreamRedirect cout{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0) << test_case.action;
        server.Finish();
        if (test_case.action == "show") EXPECT_EQ(nlohmann::json::parse(cout.str()), nlohmann::json::parse(test_case.response));
        else EXPECT_TRUE(cout.str().empty());
    }
}

TEST(ExceptionSafeMain, maps_vllm_video_list_authentication_to_cli_request)
{
    const std::string response_body{ R"({"object":"list","data":[{"id":"video-123","status":"completed","created_at":1}]})" };
    LoopbackHttpServer server{ [&response_body](const LoopbackHttpServer::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_EQ(request.target(), "/v1/videos");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer video-list-key");
        EXPECT_EQ(request["X-Proxy-Token"], "video-list-cli");
        EXPECT_TRUE(request.body().empty());
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "videos", "list", "--backend", "vllm", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--api-key", "video-list-key", "--http-headers",
        R"({"X-Proxy-Token":"video-list-cli"})", "--logging-file", "" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(nlohmann::json::parse(cout.str()), nlohmann::json::parse(response_body));
}

TEST(ExceptionSafeMain, saves_vllm_sync_video_output_to_mp4_file)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-video-sync-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };

    std::string mp4_bytes(12U, 'x');
    mp4_bytes.replace(4U, 4U, "ftyp");
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &mp4_bytes](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/videos/sync");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer video-sync-key");
        EXPECT_EQ(request["X-Proxy-Token"], "video-sync");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_NE(request.body().find("name=\"prompt\"\r\n\r\nsunset timelapse\r\n"), std::string::npos);
        EXPECT_NE(request.body().find("name=\"model\"\r\n\r\nvideo-model\r\n"), std::string::npos);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "video/mp4");
        response.body() = mp4_bytes;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "videos", "create-sync", "--backend", "vllm", "--model", "video-model",
        "--request-json", R"({"prompt":"sunset timelapse"})", "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--api-key", "video-sync-key", "--http-headers", R"({"X-Proxy-Token":"video-sync"})",
        "--path-base", output_root.string(), "--logging-file", "", "--output-file", "renders/sunset" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    const std::filesystem::path video_path{ output_root / "renders" / "sunset.mp4" };
    std::ifstream video{ video_path, std::ios::binary };
    ASSERT_TRUE(video.is_open()) << video_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ video }, std::istreambuf_iterator<char>{} }), mp4_bytes);
}

TEST(ExceptionSafeMain, saves_vllm_video_depth_and_npz_outputs)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-video-depth-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root);
    std::string input_video(12U, 'v');
    input_video.replace(4U, 4U, "ftyp");
    std::string mp4_bytes(12U, 'x');
    mp4_bytes.replace(4U, 4U, "ftyp");
    const std::string depth_bytes{ "PK\003\004npz" };
    {
        std::ofstream input{ output_root / "walk.mp4", std::ios::binary };
        ASSERT_TRUE(input.is_open());
        input.write(input_video.data(), static_cast<std::streamsize>(input_video.size()));
    }
    const std::string response_body{ R"({"created":1,"model":"depth-model","width":1,"height":1,"num_frames":1,"fps":24,"frame_indices":[0],"metric":false,"inverse":false,"depth_min":0,"depth_max":1,"video":")"
        + hermit::string_utils::Base64Encode(mp4_bytes) + R"(","depth":")"
        + hermit::string_utils::Base64Encode(depth_bytes) + R"(","cameras":null})" };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/videos/depth");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_NE(request.body().find("name=\"video\"; filename=\"walk.mp4\""), std::string::npos);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "videos", "depth", "--backend", "vllm", "--input-video", "walk.mp4",
        "--model", "depth-model", "--request-json", R"({"return_depth":true})", "--backend-host", "127.0.0.1",
        "--backend-port", server.port(), "--path-base", output_root.string(), "--logging-file", "", "--output-file", "results/depth" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    for (const auto& [relative_path, expected] : std::array<std::pair<std::filesystem::path, std::string>, 2>{
        std::pair{ std::filesystem::path{ "results/depth.mp4" }, mp4_bytes },
        std::pair{ std::filesystem::path{ "results/depth.npz" }, depth_bytes } })
    {
        std::ifstream output{ output_root / relative_path, std::ios::binary };
        ASSERT_TRUE(output.is_open()) << relative_path;
        EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), expected);
    }
}

TEST(ExceptionSafeMain, saves_vllm_video_body_vertices_output)
{
    const std::filesystem::path output_root{ std::filesystem::current_path() / "runtime-vllm-video-bodies-output-test" };
    std::filesystem::remove_all(output_root);
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::filesystem::remove_all(path); }
    } cleanup{ output_root };
    std::filesystem::create_directories(output_root);
    std::string input_video(12U, 'v');
    input_video.replace(4U, 4U, "ftyp");
    {
        std::ofstream input{ output_root / "walk.mp4", std::ios::binary };
        ASSERT_TRUE(input.is_open());
        input.write(input_video.data(), static_cast<std::streamsize>(input_video.size()));
    }
    {
        std::ofstream frames{ output_root / "frames.json" };
        ASSERT_TRUE(frames.is_open());
        frames << R"([{"frame_index":0,"instances":[{"id":7,"box":[1,2,8,9]}]}])";
        std::ofstream intrinsics{ output_root / "intrinsics.json" };
        ASSERT_TRUE(intrinsics.is_open());
        intrinsics << R"([[[1000,0,320],[0,1000,240],[0,0,1]]])";
    }
    const auto zeros = [](std::size_t count)
    {
        nlohmann::json result = nlohmann::json::array();
        for (std::size_t i{}; i < count; ++i) result.push_back(0.0);
        return result;
    };
    nlohmann::json keypoint_names = nlohmann::json::array();
    nlohmann::json keypoints_3d = nlohmann::json::array();
    nlohmann::json keypoints_2d = nlohmann::json::array();
    for (std::size_t i{}; i < 70U; ++i)
    {
        keypoint_names.push_back("keypoint_" + std::to_string(i));
        keypoints_3d.push_back(zeros(3U));
        keypoints_2d.push_back(zeros(2U));
    }
    const std::string vertices{ "PK\003\004npz" };
    const nlohmann::json body{ { "id", 7 }, { "box", { 1, 2, 8, 9 } }, { "focal_length", 1000.0 },
        { "camera_translation", zeros(3U) }, { "keypoints_3d", keypoints_3d }, { "keypoints_2d", keypoints_2d },
        { "global_rotation", zeros(3U) }, { "body_pose", zeros(133U) }, { "hand_pose", zeros(108U) },
        { "shape", zeros(45U) }, { "scale", zeros(28U) } };
    const nlohmann::json response_json{ { "created", 1 }, { "model", "body-model" }, { "width", 640 }, { "height", 480 },
        { "num_frames", 1 }, { "fps", 24.0 }, { "keypoint_names", keypoint_names },
        { "skeleton", nlohmann::json::array({ nlohmann::json::array({ 0, 1 }) }) }, { "convention", "opencv" },
        { "frames", nlohmann::json::array({ nlohmann::json{ { "frame_index", 0 },
            { "bodies", nlohmann::json::array({ body }) } } }) },
        { "vertices", hermit::string_utils::Base64Encode(vertices) } };
    const std::string response_body{ response_json.dump() };
    std::size_t request_count{};
    LoopbackHttpServer server{ [&request_count, &response_body](const LoopbackHttpServer::Request& request)
    {
        ++request_count;
        EXPECT_EQ(request.method(), boost::beast::http::verb::post);
        EXPECT_EQ(request.target(), "/v1/videos/bodies");
        EXPECT_EQ(request[boost::beast::http::field::authorization], "Bearer body-loopback-key");
        EXPECT_EQ(request["X-Proxy-Token"], "body-proxy");
        EXPECT_THAT(request[boost::beast::http::field::content_type], testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_NE(request.body().find("name=\"video\"; filename=\"walk.mp4\""), std::string::npos);
        EXPECT_NE(request.body().find("vvvvftyp"), std::string::npos);
        EXPECT_NE(request.body().find("name=\"frames\"; filename=\"frames.json\""), std::string::npos);
        EXPECT_NE(request.body().find(R"([{"frame_index":0,"instances":[{"id":7,"box":[1,2,8,9]}]}])"), std::string::npos);
        EXPECT_NE(request.body().find("name=\"intrinsics\"; filename=\"intrinsics.json\""), std::string::npos);
        EXPECT_NE(request.body().find("1000,0,320"), std::string::npos);
        EXPECT_NE(request.body().find("name=\"model\"\r\n\r\nbody-model"), std::string::npos);
        EXPECT_NE(request.body().find("name=\"return_vertices\"\r\n\r\ntrue"), std::string::npos);
        LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
        response.set(boost::beast::http::field::content_type, "application/json");
        response.body() = response_body;
        return response;
    } };
    CommandLineArgs args{ "Hermit.exe", "videos", "bodies", "--backend", "vllm", "--input-video", "walk.mp4",
        "--video-frames-file", "frames.json", "--video-intrinsics-file", "intrinsics.json", "--model", "body-model",
        "--request-json", R"({"return_vertices":true})", "--api-key", "body-loopback-key", "--http-headers", R"({"X-Proxy-Token":"body-proxy"})",
        "--backend-host", "127.0.0.1", "--backend-port", server.port(),
        "--path-base", output_root.string(), "--logging-file", "", "--output-file", "results/bodies" };
    const ScopedOstreamRedirect cout{ boost::nowide::cout };

    EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
    server.Finish();
    EXPECT_EQ(request_count, 1U);
    const std::filesystem::path vertices_path{ output_root / "results" / "bodies.npz" };
    std::ifstream output{ vertices_path, std::ios::binary };
    ASSERT_TRUE(output.is_open()) << vertices_path;
    EXPECT_EQ((std::string{ std::istreambuf_iterator<char>{ output }, std::istreambuf_iterator<char>{} }), vertices);
}

