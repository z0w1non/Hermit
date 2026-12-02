#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include "generation.hpp"
#include "errors.hpp"

TEST(cu, multipart_helpers)
{
    const std::string boundary{ "boundary" };
    EXPECT_EQ(hermit::cu::MakeImageContentType(boundary), "multipart/form-data; boundary=boundary");
    const std::string body{ hermit::cu::MakeImageBody("data", "image.png", boundary, true) };
    EXPECT_THAT(body, testing::HasSubstr("image.png"));
    EXPECT_THAT(body, testing::HasSubstr("data"));
}

TEST(cu, multipart_body_can_omit_overwrite_field)
{
    const std::string body{ hermit::cu::MakeImageBody("data", "image.png", "boundary", false) };
    EXPECT_THAT(body, testing::HasSubstr("--boundary--"));
    EXPECT_THAT(body, testing::Not(testing::HasSubstr("name=\"overwrite\"")));
}

TEST(cu, uploads_assets_with_repeated_tags_and_metadata)
{
    hermit::Config cfg;
    cfg.cu.host = "comfy-host";
    cfg.cu.port = "8188";
    cfg.cu.api_action = "asset-upload";
    cfg.cu.upload_file = "assets/model.bin";
    cfg.cu.api_options = R"({"name":"sample","tags":["output","project:demo"],"user_metadata":{"source":"hermit"},"mime_type":"application/octet-stream"})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
    {
        EXPECT_EQ(path.filename(), "model.bin");
        EXPECT_EQ(mode, std::ios::binary);
        return std::string{ "\0\x01\xFF", 3 };
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/assets");
        EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"file\"; filename=\"model.bin\""));
        EXPECT_THAT(request.body, testing::HasSubstr(std::string{ "\0\x01\xFF", 3 }));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"tags\"\r\n\r\noutput"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"tags\"\r\n\r\nproject:demo"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"user_metadata\"\r\n\r\n{\"source\":\"hermit\"}"));
        return hermit::public_api::HttpResponseData{ 201,
            R"({"id":"asset-id","name":"sample","created_new":true,"created_at":"2026-12-02T00:00:00Z","updated_at":"2026-12-02T00:00:00Z","tags":["output","project:demo"],"user_metadata":{"source":"hermit"}})", "application/json" };
    } };
    EXPECT_THAT(hermit::cu::ManageApi(cfg, executor, reader), testing::HasSubstr("\"created_new\":true"));
}

TEST(cu, creates_assets_from_an_existing_hash_without_a_file)
{
    hermit::Config cfg;
    cfg.cu.api_action = "asset-upload";
    cfg.cu.api_options = R"({"hash":"blake3:0000000000000000000000000000000000000000000000000000000000000000","tags":["output"]})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode) -> std::string
    {
        ADD_FAILURE() << "Hash-only asset creation must not read a file";
        return {};
    } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_THAT(request.body, testing::Not(testing::HasSubstr("name=\"file\"")));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"hash\"\r\n\r\nblake3:0000000000000000000000000000000000000000000000000000000000000000"));
        EXPECT_THAT(request.body, testing::HasSubstr("name=\"tags\"\r\n\r\noutput"));
        return hermit::public_api::HttpResponseData{ 201,
            R"({"id":"asset-id","name":"0123456789abcdef","created_new":true,"created_at":"2026-12-02T00:00:00Z","updated_at":"2026-12-02T00:00:00Z","tags":["output"],"user_metadata":{}})", "application/json" };
    } };
    EXPECT_NO_THROW(hermit::cu::ManageApi(cfg, executor, reader));
}

TEST(cu, rejects_malformed_asset_created_responses)
{
    hermit::Config cfg;
    cfg.cu.api_action = "asset-upload";
    cfg.cu.upload_file = "model.bin";
    cfg.cu.api_options = R"({"tags":["output"]})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode) { return "data"; } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 201, R"({"id":"asset-id","name":"model.bin"})", "application/json" };
    } };
    EXPECT_THROW(hermit::cu::ManageApi(cfg, executor, reader), std::runtime_error);
}

TEST(cu, validates_reused_asset_status_against_created_new)
{
    hermit::Config cfg;
    cfg.cu.api_action = "asset-upload";
    cfg.cu.upload_file = "model.bin";
    cfg.cu.api_options = R"({"tags":["output"]})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode) { return "data"; } };
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"asset-id","name":"model.bin","created_new":false,"created_at":"2026-12-02T00:00:00Z","updated_at":"2026-12-02T00:00:00Z","tags":["output"],"user_metadata":{}})",
            "application/json" };
    } };
    EXPECT_NO_THROW(hermit::cu::ManageApi(cfg, executor, reader));
}

TEST(cu, rejects_invalid_asset_tags_before_upload)
{
    hermit::Config cfg;
    cfg.cu.api_action = "asset-upload";
    cfg.cu.upload_file = "model.bin";
    cfg.cu.api_options = R"({"tags":["models"]})";
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode) { return "data"; } };
    bool request_sent{};
    const hermit::public_api::HttpExecutor executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
    {
        request_sent = true;
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::cu::ManageApi(cfg, executor, reader), std::invalid_argument);
    EXPECT_FALSE(request_sent);
}

TEST(cu, uploads_images_and_masks_through_multipart_api)
{
    const std::string image_data{ '\0', '\x01', static_cast<char>(0xFF) };
    struct UploadCase
    {
        std::string action;
        std::string target;
        std::string options;
        std::vector<std::string> expected_fields;
    };
    const std::vector<UploadCase> cases
    {
        { "upload-image", "/upload/image", R"({"overwrite":false,"type":"input","subfolder":"refs"})",
            { "name=\"overwrite\"\r\n\r\nfalse", "name=\"type\"\r\n\r\ninput", "name=\"subfolder\"\r\n\r\nrefs" } },
        { "upload-mask", "/upload/mask", R"({"original_ref":{"filename":"base.png","type":"output","subfolder":"nested"},"type":"input","subfolder":"masks"})",
            { "name=\"original_ref\"\r\n\r\n{\"filename\":\"base.png\",\"subfolder\":\"nested\",\"type\":\"output\"}",
                "name=\"type\"\r\n\r\ninput", "name=\"subfolder\"\r\n\r\nmasks" } }
    };

    for (const UploadCase& test_case : cases)
    {
        hermit::Config cfg;
        cfg.cu.host = "comfy-host";
        cfg.cu.port = "8188";
        cfg.cu.upload_image_target = "/upload/image";
        cfg.cu.upload_file = "images/input.png";
        cfg.cu.api_action = test_case.action;
        cfg.cu.api_options = test_case.options;
        cfg.timeout_connect = 3;
        cfg.timeout_request = 9;
        bool file_read{};
        const hermit::filesystem::FileReader reader{ [&file_read, &image_data](const std::filesystem::path& path,
            std::ios_base::openmode mode)
        {
            EXPECT_EQ(path.filename(), "input.png");
            EXPECT_EQ(mode, std::ios::binary);
            file_read = true;
            return image_data;
        } };
        bool request_sent{};
        const hermit::public_api::HttpExecutor executor{ [&test_case, &image_data, &request_sent](const hermit::public_api::HttpRequestData& request)
        {
            request_sent = true;
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
            EXPECT_EQ(request.host, "comfy-host");
            EXPECT_EQ(request.port, "8188");
            EXPECT_EQ(request.target, test_case.target);
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
            EXPECT_THAT(request.content_type, testing::StartsWith("multipart/form-data; boundary="));
            EXPECT_THAT(request.body, testing::HasSubstr("name=\"image\"; filename=\"input.png\""));
            EXPECT_THAT(request.body, testing::HasSubstr(image_data));
            for (const std::string& field : test_case.expected_fields)
            {
                EXPECT_THAT(request.body, testing::HasSubstr(field));
            }
            return hermit::public_api::HttpResponseData{ 200, R"({"name":"uploaded.png","subfolder":"","type":"input"})", "application/json" };
        } };

        const std::string response{ hermit::cu::ManageApi(cfg, executor, reader) };

        EXPECT_EQ(response, R"({"name":"uploaded.png","subfolder":"","type":"input"})");
        EXPECT_TRUE(file_read);
        EXPECT_TRUE(request_sent);
    }

    EXPECT_THROW(hermit::cu::MakeImageBody("data", "bad\r\nname.png", "boundary", true), std::invalid_argument);

    hermit::Config cfg;
    cfg.cu.api_action = "upload-mask";
    cfg.cu.upload_file = "mask.png";
    cfg.cu.api_options = R"({"original_ref":{"filename":"base.png"}})";
    bool request_sent{};
    const hermit::public_api::HttpExecutor executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
    {
        request_sent = true;
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    const hermit::filesystem::FileReader failing_reader{ [](const std::filesystem::path&, std::ios_base::openmode) -> std::string
    {
        throw std::runtime_error{ "file read failed" };
    } };
    EXPECT_THROW(hermit::cu::ManageApi(cfg, executor, failing_reader), std::runtime_error);
    EXPECT_FALSE(request_sent);
}

TEST(cu, generated_file_info_is_received_from_history)
{
    hermit::Config cfg;
    cfg.cu.host = "localhost";
    cfg.cu.port = "8188";
    std::vector<std::string> targets;
    const hermit::Tcp::RequestExecutor executor{ [&targets](std::string_view host, std::string_view port,
        const hermit::Tcp::Request& request)
    {
        EXPECT_EQ(host, "localhost");
        EXPECT_EQ(port, "8188");
        targets.emplace_back(request.target());
        hermit::Tcp::Response response{ boost::beast::http::status::ok, 11 };
        response.body() = R"({"prompt-1":{"outputs":{"node":{"images":[{"filename":"image.png","subfolder":"nested","type":"output"}]}}}})";
        response.prepare_payload();
        return response;
    } };
    const hermit::cu::WaitFunction wait{ [](std::chrono::milliseconds duration) { EXPECT_EQ(duration.count(), 1000); } };

    const std::vector<hermit::cu::GeneratedFileInfo> files{
        hermit::cu::ReceiveGeneratedFileInfo(cfg, "prompt-1", executor, wait) };

    ASSERT_EQ(files.size(), 1);
    EXPECT_EQ(files.front().filename, "image.png");
    EXPECT_EQ(files.front().subfolder, "nested");
    EXPECT_EQ(files.front().type, "output");
    ASSERT_EQ(targets.size(), 1);
    EXPECT_THAT(targets.front(), testing::HasSubstr("/history/prompt-1"));
}

TEST(cu, generated_files_use_injected_storage_and_preserve_subdirectories)
{
    hermit::Config cfg;
    cfg.cu.host = "localhost";
    cfg.cu.port = "8188";
    cfg.cu.output_directory = "generated";
    cfg.cu.preserve_subdirectories = true;
    const std::vector<hermit::cu::GeneratedFileInfo> files{ { "image.png", "nested/folder", "output" } };
    hermit::public_api::BinaryStorage stored;
    std::string stored_path;
    std::string stored_data;
    stored = [&stored_path, &stored_data](std::string_view path, std::string_view data)
    {
        stored_path = path;
        stored_data = data;
    };
    const hermit::Tcp::RequestExecutor executor{ [](std::string_view, std::string_view, const hermit::Tcp::Request& request)
    {
        EXPECT_EQ(request.method(), boost::beast::http::verb::get);
        EXPECT_THAT(request.target(), testing::HasSubstr("filename=image.png"));
        EXPECT_THAT(request.target(), testing::HasSubstr("subfolder=nested/folder"));
        hermit::Tcp::Response response{ boost::beast::http::status::ok, 6 };
        response.body() = std::string{ "\0\x01\xFF", 3 };
        response.prepare_payload();
        return response;
    } };

    hermit::cu::WriteGeneratedFiles(cfg, files, executor, stored);

    EXPECT_EQ(std::filesystem::path{ stored_path }, std::filesystem::path{ "generated" } / "nested" / "folder" / "image.png");
    EXPECT_EQ(stored_data, std::string({ '\0', '\x01', static_cast<char>(0xFF) }));
}

TEST(cu, generated_file_names_are_sanitized)
{
    hermit::Config cfg;
    cfg.cu.output_directory = "generated";
    const std::vector<hermit::cu::GeneratedFileInfo> files{ { "../bad:name?.png", "", "output" } };
    std::string stored_path;
    const hermit::public_api::BinaryStorage stored{ [&stored_path](std::string_view path, std::string_view)
    {
        stored_path = path;
    } };
    const hermit::Tcp::RequestExecutor executor{ [](std::string_view, std::string_view, const hermit::Tcp::Request&)
    {
        hermit::Tcp::Response response{ boost::beast::http::status::ok, 0 };
        response.prepare_payload();
        return response;
    } };

    hermit::cu::WriteGeneratedFiles(cfg, files, executor, stored);

    EXPECT_EQ(std::filesystem::path{ stored_path }, std::filesystem::path{ "generated" } / "badname.png");
}

TEST(cu, generated_file_subfolder_traversal_is_rejected_before_request)
{
    hermit::Config cfg;
    cfg.cu.output_directory = "generated";
    cfg.cu.preserve_subdirectories = true;
    const std::vector<hermit::cu::GeneratedFileInfo> files{ { "image.png", "../../outside", "output" } };
    bool request_called{};
    const hermit::Tcp::RequestExecutor executor{ [&request_called](std::string_view, std::string_view, const hermit::Tcp::Request&)
    {
        request_called = true;
        return hermit::Tcp::Response{};
    } };
    const hermit::public_api::BinaryStorage stored{ [](std::string_view, std::string_view) {} };

    EXPECT_THROW(hermit::cu::WriteGeneratedFiles(cfg, files, executor, stored), hermit::ComfyUiGenerationException);
    EXPECT_FALSE(request_called);
}

TEST(cu, generated_file_storage_failure_is_propagated)
{
    hermit::Config cfg;
    cfg.cu.output_directory = "generated";
    const std::vector<hermit::cu::GeneratedFileInfo> files{ { "image.png", "", "output" } };
    const hermit::Tcp::RequestExecutor executor{ [](std::string_view, std::string_view, const hermit::Tcp::Request&)
    {
        hermit::Tcp::Response response{ boost::beast::http::status::ok, 0 };
        response.prepare_payload();
        return response;
    } };
    const hermit::public_api::BinaryStorage storage{ [](std::string_view, std::string_view)
    {
        throw std::runtime_error{ "storage failure" };
    } };

    EXPECT_THROW(hermit::cu::WriteGeneratedFiles(cfg, files, executor, storage), std::runtime_error);
}

TEST(cu, rejects_non_success_status_from_injected_executors)
{
    hermit::Config cfg;
    cfg.cu.host = "localhost";
    cfg.cu.port = "8188";
    const hermit::Tcp::RequestExecutor tcp_executor{ [](std::string_view, std::string_view, const hermit::Tcp::Request&)
    {
        return hermit::Tcp::Response{ boost::beast::http::status::internal_server_error, 0 };
    } };
    const hermit::public_api::HttpExecutor http_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 500, "server error" };
    } };
    bool storage_called{};
    const hermit::public_api::BinaryStorage storage{ [&storage_called](std::string_view, std::string_view)
    {
        storage_called = true;
    } };

    EXPECT_THROW(hermit::cu::SendRequest(cfg, "{}", tcp_executor), hermit::HttpStatusException);
    EXPECT_THROW(hermit::cu::WriteGeneratedFiles(cfg, { { "image.png", "", "output" } }, tcp_executor, storage), hermit::HttpStatusException);
    EXPECT_THROW(hermit::cu::WriteGeneratedFiles(cfg, { { "image.png", "", "output" } }, http_executor, storage), hermit::HttpStatusException);
    EXPECT_FALSE(storage_called);
}

TEST(cu, routes_queue_and_control_operations_with_json_contracts)
{
    struct ApiCase
    {
        std::string action;
        hermit::public_api::HttpMethod method;
        std::string target;
        std::string node_class;
        std::string model_folder;
        std::string options;
        std::string expected_body;
        std::string prompt_id;
    };
    const std::vector<ApiCase> cases
    {
        { "queue", hermit::public_api::HttpMethod::kGet, "/queue", "", "", "", "", "" },
        { "queue-update", hermit::public_api::HttpMethod::kPost, "/queue", "", "", R"({"clear":true})", R"({"clear":true})", "" },
        { "history", hermit::public_api::HttpMethod::kGet, "/history?max_items=5&offset=2", "", "", R"({"max_items":5,"offset":2})", "", "" },
        { "history-item", hermit::public_api::HttpMethod::kGet, "/history/prompt%2Fid", "", "", "", "", "prompt/id" },
        { "history-update", hermit::public_api::HttpMethod::kPost, "/history", "", "", R"({"clear":true})", R"({"clear":true})", "" },
        { "history-update", hermit::public_api::HttpMethod::kPost, "/history", "", "", R"({"delete":["prompt-1","prompt-2"]})", R"({"delete":["prompt-1","prompt-2"]})", "" },
        { "interrupt", hermit::public_api::HttpMethod::kPost, "/interrupt", "", "", R"({"prompt_id":"job-1"})", R"({"prompt_id":"job-1"})", "" },
        { "free", hermit::public_api::HttpMethod::kPost, "/free", "", "", R"({"unload_models":true,"free_memory":true})", R"({"unload_models":true,"free_memory":true})", "" },
        { "object-info", hermit::public_api::HttpMethod::kGet, "/object_info", "", "", "", "", "" },
        { "object-info", hermit::public_api::HttpMethod::kGet, "/object_info/LoadImage%2Fnode", "LoadImage/node", "", "", "", "" },
        { "models", hermit::public_api::HttpMethod::kGet, "/models", "", "", "", "", "" },
        { "models-folder", hermit::public_api::HttpMethod::kGet, "/models/checkpoints%2Fsecondary", "", "checkpoints/secondary", "", "", "" },
        { "embeddings", hermit::public_api::HttpMethod::kGet, "/embeddings", "", "", "", "", "" },
        { "extensions", hermit::public_api::HttpMethod::kGet, "/extensions", "", "", "", "", "" },
        { "features", hermit::public_api::HttpMethod::kGet, "/features", "", "", "", "", "" },
        { "system-stats", hermit::public_api::HttpMethod::kGet, "/system_stats", "", "", "", "", "" },
        { "default-workflow", hermit::public_api::HttpMethod::kGet, "/default_workflow", "", "", "", "", "" },
        { "prompt-status", hermit::public_api::HttpMethod::kGet, "/prompt", "", "", "", "", "" },
        { "workflow-templates", hermit::public_api::HttpMethod::kGet, "/workflow_templates", "", "", "", "", "" },
        { "i18n", hermit::public_api::HttpMethod::kGet, "/i18n", "", "", "", "", "" },
        { "web-ui", hermit::public_api::HttpMethod::kGet, "/", "", "", "", "", "" },
        { "users", hermit::public_api::HttpMethod::kGet, "/users", "", "", "", "", "" },
        { "user-create", hermit::public_api::HttpMethod::kPost, "/users", "", "", R"({"username":"Test User"})", R"({"username":"Test User"})", "" },
        { "jobs", hermit::public_api::HttpMethod::kGet, "/api/jobs?limit=20&offset=4&sort_by=created_at&sort_order=desc&status=pending,failed&workflow_id=workflow+one", "", "", R"({"status":"pending,failed","workflow_id":"workflow one","sort_by":"created_at","sort_order":"desc","limit":20,"offset":4})", "", "" },
        { "job", hermit::public_api::HttpMethod::kGet, "/api/jobs/job%2Fone", "", "", "", "", "job/one" },
        { "job-cancel", hermit::public_api::HttpMethod::kPost, "/api/jobs/job%2Fone/cancel", "", "", "", "{}", "job/one" },
        { "jobs-cancel", hermit::public_api::HttpMethod::kPost, "/api/jobs/cancel", "", "", R"({"job_ids":["job-1","job-2"]})", R"({"job_ids":["job-1","job-2"]})", "" }
    };
    for (const ApiCase& test_case : cases)
    {
        hermit::Config cfg;
        cfg.cu.host = "comfy-host";
        cfg.cu.port = "8188";
        cfg.cu.api_action = test_case.action;
        cfg.cu.api_node_class = test_case.node_class;
        cfg.cu.api_model_folder = test_case.model_folder;
        cfg.cu.api_options = test_case.options;
        cfg.cu.api_prompt_id = test_case.prompt_id;
        cfg.timeout_connect = 3;
        cfg.timeout_request = 9;
        const hermit::public_api::HttpExecutor executor{ [&test_case](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, test_case.method);
            EXPECT_EQ(request.host, "comfy-host");
            EXPECT_EQ(request.port, "8188");
            EXPECT_EQ(request.target, test_case.target);
            if (test_case.expected_body.empty())
            {
                EXPECT_TRUE(request.body.empty());
            }
            else
            {
                EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(test_case.expected_body));
            }
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 3 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 9 });
            return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
        } };
        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), "{}") << test_case.action;
    }
}

TEST(cu, selects_api_prefixed_route_aliases_without_double_prefixing)
{
    struct RouteCase
    {
        std::string action;
        std::string expected_target;
        std::string template_path;
    };
    const std::vector<RouteCase> cases
    {
        { "system-stats", "/api/system_stats", "" },
        { "web-ui", "/api/", "" },
        { "jobs", "/api/jobs", "" },
        { "template-file", "/api/workflow_templates/example-node/workflow.json", "example-node/workflow.json" }
    };

    for (const RouteCase& test_case : cases)
    {
        hermit::Config cfg;
        cfg.cu.host = "comfy-host";
        cfg.cu.port = "8188";
        cfg.cu.api_action = test_case.action;
        cfg.cu.api_prefix = "api";
        cfg.cu.api_template_path = test_case.template_path;
        const hermit::public_api::HttpExecutor executor{ [&test_case](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.target, test_case.expected_target);
            return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
        } };
        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), "{}") << test_case.action;
    }
}

TEST(cu, forwards_optional_asset_api_operations_with_raw_request_contracts)
{
    struct RequestCase
    {
        std::string method;
        hermit::public_api::HttpMethod expected_method;
        std::string path;
        std::string body;
        std::string content_type;
        bool use_body_file;
        bool raw_response;
    };
    const std::string asset_id{ "01234567-89ab-cdef-0123-456789abcdef" };
    const std::vector<RequestCase> cases
    {
        { "GET", hermit::public_api::HttpMethod::kGet, "/api/assets?tags_all=output&limit=20", "", "", false, false },
        { "HEAD", hermit::public_api::HttpMethod::kHead, "/api/assets/hash/blake3%3A0123456789abcdef", "", "", false, false },
        { "GET", hermit::public_api::HttpMethod::kGet, "/api/assets/" + asset_id, "", "", false, false },
        { "GET", hermit::public_api::HttpMethod::kGet, "/api/assets/" + asset_id + "/content", "", "", false, true },
        { "POST", hermit::public_api::HttpMethod::kPost, "/api/assets/from-hash", R"({"hash":"blake3:0123456789abcdef","tags":["output"]})", "application/json", false, false },
        { "POST", hermit::public_api::HttpMethod::kPost, "/api/assets", "", "multipart/form-data; boundary=upload", true, false },
        { "PUT", hermit::public_api::HttpMethod::kPut, "/api/assets/" + asset_id, R"({"name":"renamed"})", "application/json", false, false },
        { "DELETE", hermit::public_api::HttpMethod::kDelete, "/api/assets/" + asset_id, "", "", false, false },
        { "GET", hermit::public_api::HttpMethod::kGet, "/api/tags?prefix=model_type", "", "", false, false },
        { "POST", hermit::public_api::HttpMethod::kPost, "/api/assets/" + asset_id + "/tags", R"({"tags":["favorite"]})", "application/json", false, false },
        { "DELETE", hermit::public_api::HttpMethod::kDelete, "/api/assets/" + asset_id + "/tags", R"({"tags":["favorite"]})", "application/json", false, false },
        { "GET", hermit::public_api::HttpMethod::kGet, "/api/assets/tags/refine?tags_any=output", "", "", false, false }
    };
    const std::string file_body{ '\0', static_cast<char>(0xFF), 'A' };

    for (const RequestCase& test_case : cases)
    {
        hermit::Config cfg;
        cfg.cu.host = "comfy-host";
        cfg.cu.port = "8188";
        cfg.cu.api_action = "request";
        cfg.cu.api_method = test_case.method;
        cfg.cu.api_path = test_case.path;
        cfg.cu.api_options = test_case.body;
        cfg.cu.api_content_type = test_case.content_type;
        cfg.cu.api_prefix = "api";
        cfg.cu.api_headers = R"({"X-Client":"asset-contract"})";
        cfg.cu.api_raw_response = test_case.raw_response;
        if (test_case.use_body_file) cfg.cu.api_body_file = "asset-upload.bin";
        const hermit::filesystem::FileReader reader{ [&file_body, &test_case](const std::filesystem::path& path,
            std::ios_base::openmode mode)
        {
            EXPECT_EQ(path.filename(), "asset-upload.bin");
            EXPECT_EQ(mode, std::ios::binary);
            EXPECT_TRUE(test_case.use_body_file);
            return file_body;
        } };
        const hermit::public_api::HttpExecutor executor{ [&test_case, &file_body](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, test_case.expected_method);
            EXPECT_EQ(request.host, "comfy-host");
            EXPECT_EQ(request.port, "8188");
            EXPECT_EQ(request.target, test_case.path);
            EXPECT_EQ(request.content_type, test_case.content_type);
            EXPECT_EQ(request.body, test_case.use_body_file ? file_body : test_case.body);
            EXPECT_EQ(request.headers.at("X-Client"), "asset-contract");
            return hermit::public_api::HttpResponseData{ 200, "response", test_case.content_type };
        } };

        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor, reader), "response") << test_case.path;
        EXPECT_EQ(hermit::cu::ApiReturnsBinary(cfg.cu), test_case.raw_response) << test_case.path;
    }
}

TEST(cu, forwards_builtin_manager_and_experimental_model_routes)
{
    struct RequestCase
    {
        std::string path;
        bool raw_response;
    };
    const std::vector<RequestCase> cases
    {
        { "/experiment/models", false },
        { "/experiment/models/checkpoints", false },
        { "/experiment/models/preview/checkpoints/0/model.preview.png", true },
        { "/global_subgraphs", false },
        { "/global_subgraphs/example-subgraph", false },
        { "/node_replacements", false }
    };

    for (const RequestCase& test_case : cases)
    {
        hermit::Config cfg;
        cfg.cu.host = "comfy-host";
        cfg.cu.port = "8188";
        cfg.cu.api_action = "request";
        cfg.cu.api_method = "GET";
        cfg.cu.api_path = "/api" + test_case.path;
        cfg.cu.api_prefix = "api";
        cfg.cu.api_raw_response = test_case.raw_response;
        const hermit::public_api::HttpExecutor executor{ [&test_case](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, "/api" + test_case.path);
            return hermit::public_api::HttpResponseData{ 200, "response", test_case.raw_response ? "image/png" : "application/json" };
        } };

        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), "response") << test_case.path;
        EXPECT_EQ(hermit::cu::ApiReturnsBinary(cfg.cu), test_case.raw_response) << test_case.path;
    }
}

TEST(cu, keeps_internal_subapp_routes_unprefixed)
{
    struct RequestCase
    {
        std::string method;
        hermit::public_api::HttpMethod expected_method;
        std::string path;
        std::string body;
    };
    const std::vector<RequestCase> cases
    {
        { "GET", hermit::public_api::HttpMethod::kGet, "/internal/logs", "" },
        { "GET", hermit::public_api::HttpMethod::kGet, "/internal/logs/raw", "" },
        { "PATCH", hermit::public_api::HttpMethod::kPatch, "/internal/logs/subscribe", R"({"clientId":"test-client","enabled":true})" },
        { "GET", hermit::public_api::HttpMethod::kGet, "/internal/folder_paths", "" },
        { "GET", hermit::public_api::HttpMethod::kGet, "/internal/files/output", "" }
    };

    for (const RequestCase& test_case : cases)
    {
        hermit::Config cfg;
        cfg.cu.host = "comfy-host";
        cfg.cu.port = "8188";
        cfg.cu.api_action = "request";
        cfg.cu.api_method = test_case.method;
        cfg.cu.api_path = test_case.path;
        cfg.cu.api_options = test_case.body;
        cfg.cu.api_prefix = "api";
        const hermit::public_api::HttpExecutor executor{ [&test_case](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, test_case.expected_method);
            EXPECT_EQ(request.target, test_case.path);
            EXPECT_EQ(request.body, test_case.body);
            return hermit::public_api::HttpResponseData{ 200, "response", "application/json" };
        } };

        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), "response") << test_case.path;
    }
}

TEST(cu, forwards_user_settings_operations_with_user_header)
{
    struct RequestCase
    {
        std::string method;
        hermit::public_api::HttpMethod expected_method;
        std::string path;
        std::string body;
        std::string content_type;
    };
    const std::vector<RequestCase> cases
    {
        { "GET", hermit::public_api::HttpMethod::kGet, "/settings", "", "" },
        { "GET", hermit::public_api::HttpMethod::kGet, "/settings/theme", "", "" },
        { "POST", hermit::public_api::HttpMethod::kPost, "/settings", R"({"theme":"dark","scale":1.2})", "application/json" },
        { "POST", hermit::public_api::HttpMethod::kPost, "/settings/theme", R"("dark")", "application/json" }
    };

    for (const RequestCase& test_case : cases)
    {
        hermit::Config cfg;
        cfg.cu.host = "comfy-host";
        cfg.cu.port = "8188";
        cfg.cu.api_action = "request";
        cfg.cu.api_method = test_case.method;
        cfg.cu.api_path = test_case.path;
        cfg.cu.api_options = test_case.body;
        cfg.cu.api_content_type = test_case.content_type;
        cfg.cu.api_prefix = "api";
        cfg.cu.api_user_id = "user-123";
        const hermit::public_api::HttpExecutor executor{ [&test_case](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, test_case.expected_method);
            EXPECT_EQ(request.target, "/api" + test_case.path);
            EXPECT_EQ(request.body, test_case.body);
            EXPECT_EQ(request.headers.at("comfy-user"), "user-123");
            EXPECT_EQ(request.content_type, test_case.content_type);
            return hermit::public_api::HttpResponseData{ 200, "response", "application/json" };
        } };

        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), "response") << test_case.path;
    }
}

TEST(cu, forwards_deploy_to_cloud_api_routes_with_caller_credentials)
{
    struct RequestCase
    {
        std::string method;
        hermit::public_api::HttpMethod expected_method;
        std::string path;
        std::string body;
        std::string content_type;
    };
    const std::vector<RequestCase> cases
    {
        { "GET", hermit::public_api::HttpMethod::kGet, "/api/deploy/summary", "", "" },
        { "POST", hermit::public_api::HttpMethod::kPost, "/api/deploy/bundle",
            R"({"workflow":{"nodes":[]},"name":"Test workflow"})", "application/json" }
    };

    for (const RequestCase& test_case : cases)
    {
        hermit::Config cfg;
        cfg.cu.host = "comfy-host";
        cfg.cu.port = "8188";
        cfg.cu.api_action = "request";
        cfg.cu.api_method = test_case.method;
        cfg.cu.api_path = test_case.path;
        cfg.cu.api_options = test_case.body;
        cfg.cu.api_content_type = test_case.content_type;
        cfg.cu.api_prefix = "api";
        cfg.cu.api_headers = R"({"Authorization":"Bearer deploy-token"})";
        const hermit::public_api::HttpExecutor executor{ [&test_case](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, test_case.expected_method);
            EXPECT_EQ(request.target, test_case.path);
            EXPECT_EQ(request.body, test_case.body);
            EXPECT_EQ(request.content_type, test_case.content_type);
            EXPECT_EQ(request.headers.at("Authorization"), "Bearer deploy-token");
            return hermit::public_api::HttpResponseData{ 200, "response", "application/json" };
        } };

        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), "response") << test_case.path;
    }
}

TEST(cu, forwards_optional_agent_http_routes_generically)
{
    struct RequestCase
    {
        std::string method;
        hermit::public_api::HttpMethod expected_method;
        std::string path;
        std::string body;
        int status;
        std::string response;
    };
    const std::vector<RequestCase> cases
    {
        { "GET", hermit::public_api::HttpMethod::kGet, "/api/agent/identity", "", 200, R"({"user_id":"user-1"})" },
        { "POST", hermit::public_api::HttpMethod::kPost, "/api/agent/owner",
            R"({"previous_credential":"previous-account-token"})", 204, "" },
        { "GET", hermit::public_api::HttpMethod::kGet, "/api/workflows", "", 200, R"({"workflows":[]})" }
    };

    for (const RequestCase& test_case : cases)
    {
        hermit::Config cfg;
        cfg.cu.host = "comfy-host";
        cfg.cu.port = "8188";
        cfg.cu.api_action = "request";
        cfg.cu.api_method = test_case.method;
        cfg.cu.api_path = test_case.path;
        cfg.cu.api_options = test_case.body;
        cfg.cu.api_prefix = "api";
        cfg.cu.api_headers = R"({"Authorization":"Bearer agent-token"})";
        const hermit::public_api::HttpExecutor executor{ [&test_case](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, test_case.expected_method);
            EXPECT_EQ(request.target, test_case.path);
            EXPECT_EQ(request.body, test_case.body);
            EXPECT_EQ(request.headers.at("Authorization"), "Bearer agent-token");
            return hermit::public_api::HttpResponseData{ test_case.status, test_case.response, "application/json" };
        } };

        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), test_case.response) << test_case.path;
    }
}

TEST(cu, routes_view_and_model_metadata_queries)
{
    struct ViewCase
    {
        std::string action;
        std::string options;
        std::string folder;
        std::string expected_target;
    };
    const std::vector<ViewCase> cases
    {
        { "view", R"({"filename":"image one.png","type":"output","subfolder":"nested","preview":"webp;90","channel":"rgb"})",
            "", "/view?channel=rgb&filename=image+one.png&preview=webp;90&subfolder=nested&type=output" },
        { "view-metadata", R"({"filename":"model one.safetensors"})", "check points",
            "/view_metadata/check%20points?filename=model+one.safetensors" }
    };

    for (const ViewCase& test_case : cases)
    {
        hermit::Config cfg;
        cfg.cu.host = "comfy-host";
        cfg.cu.port = "8188";
        cfg.cu.api_action = test_case.action;
        cfg.cu.api_options = test_case.options;
        cfg.cu.api_metadata_folder = test_case.folder;
        const std::string binary{ '\0', '\x01', static_cast<char>(0xFF) };
        bool executor_called{};
        const hermit::public_api::HttpExecutor executor{ [&test_case, &binary, &executor_called](const hermit::public_api::HttpRequestData& request)
        {
            executor_called = true;
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, test_case.expected_target);
            EXPECT_TRUE(request.body.empty());
            return hermit::public_api::HttpResponseData{ 200, binary, test_case.action == "view" ? "image/png" : "application/json" };
        } };

        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), binary);
        EXPECT_TRUE(executor_called);
        EXPECT_EQ(hermit::cu::ApiReturnsBinary(cfg.cu), test_case.action == "view");
    }

    hermit::Config unsafe_cfg;
    unsafe_cfg.cu.api_action = "view-metadata";
    unsafe_cfg.cu.api_metadata_folder = "../outside";
    unsafe_cfg.cu.api_options = R"({"filename":"model.safetensors"})";
    bool request_sent{};
    const hermit::public_api::HttpExecutor executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
    {
        request_sent = true;
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::cu::ManageApi(unsafe_cfg, executor), hermit::CommandLineException);
    EXPECT_FALSE(request_sent);
}

TEST(cu, downloads_custom_node_template_files_with_segment_encoding_and_path_validation)
{
    hermit::Config cfg;
    cfg.cu.api_action = "template-file";
    cfg.cu.api_template_path = "Example Node/example_workflows/video demo.json";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/workflow_templates/Example%20Node/example_workflows/video%20demo.json");
        return hermit::public_api::HttpResponseData{ 200, R"({"workflow":{}})", "application/json" };
    } };
    EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), R"({"workflow":{}})");

    cfg.cu.api_template_path = "Example Node/../secrets.json";
    EXPECT_THROW(hermit::cu::ManageApi(cfg, executor), boost::exception);
}

TEST(cu, routes_userdata_api_with_binary_bodies_user_header_and_safe_paths)
{
    struct UserDataCase
    {
        std::string action;
        hermit::public_api::HttpMethod method;
        std::string path;
        std::string destination;
        std::string options;
        std::string expected_target;
        std::string expected_body;
        std::string response_body;
        int status_code;
    };
    const std::string binary{ '\0', '\x01', static_cast<char>(0xFF) };
    const std::vector<UserDataCase> cases
    {
        { "userdata-list", hermit::public_api::HttpMethod::kGet, "", "", R"({"dir":"settings","recurse":"true","full_info":"true","split":"false"})",
            "/userdata?dir=settings&full_info=true&recurse=true&split=false", "", "[]", 200 },
        { "userdata-list-v2", hermit::public_api::HttpMethod::kGet, "", "", R"({"path":"folder one"})",
            "/v2/userdata?path=folder+one", "", "[]", 200 },
        { "userdata-get", hermit::public_api::HttpMethod::kGet, "nested/config.json", "", "",
            "/userdata/nested%2Fconfig.json", "", binary, 200 },
        { "userdata-put", hermit::public_api::HttpMethod::kPost, "nested/blob.bin", "", R"({"overwrite":false,"full_info":true})",
            "/userdata/nested%2Fblob.bin?full_info=true&overwrite=false", binary, R"("nested/blob.bin")", 200 },
        { "userdata-delete", hermit::public_api::HttpMethod::kDelete, "nested/blob.bin", "", "",
            "/userdata/nested%2Fblob.bin", "", "", 204 },
        { "userdata-move", hermit::public_api::HttpMethod::kPost, "source/name.bin", "archive/name.bin", R"({"overwrite":false})",
            "/userdata/source%2Fname.bin/move/archive%2Fname.bin?overwrite=false", "", R"("archive/name.bin")", 200 }
    };
    for (const UserDataCase& test_case : cases)
    {
        hermit::Config cfg;
        cfg.cu.host = "comfy-host";
        cfg.cu.port = "8188";
        cfg.cu.api_action = test_case.action;
        cfg.cu.api_options = test_case.options;
        cfg.cu.userdata_path = test_case.path;
        cfg.cu.userdata_destination = test_case.destination;
        cfg.cu.api_user_id = "example_user_123";
    cfg.cu.upload_file = "local.bin";
        const hermit::filesystem::FileReader reader{ [&binary, &test_case](const std::filesystem::path&, std::ios_base::openmode mode)
        {
            EXPECT_TRUE((mode & std::ios_base::binary) != 0);
            return binary;
        } };
        const hermit::public_api::HttpExecutor executor{ [&test_case, &binary](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, test_case.method);
            EXPECT_EQ(request.host, "comfy-host");
            EXPECT_EQ(request.port, "8188");
            EXPECT_EQ(request.target, test_case.expected_target);
            EXPECT_EQ(request.body, test_case.expected_body);
            EXPECT_EQ(request.headers.at("comfy-user"), "example_user_123");
            if (test_case.action == "userdata-put") EXPECT_EQ(request.content_type, "application/octet-stream");
            return hermit::public_api::HttpResponseData{ test_case.status_code, test_case.response_body,
                test_case.action == "userdata-get" ? "application/octet-stream" : "application/json" };
        } };
        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor, reader), test_case.response_body) << test_case.action;
        EXPECT_EQ(hermit::cu::ApiReturnsBinary(cfg.cu), test_case.action == "userdata-get") << test_case.action;
    }

    hermit::Config unsafe_cfg;
    unsafe_cfg.cu.api_action = "userdata-get";
    unsafe_cfg.cu.userdata_path = "nested/../secrets.json";
    bool request_sent{};
    const hermit::public_api::HttpExecutor executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
    {
        request_sent = true;
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    EXPECT_THROW(hermit::cu::ManageApi(unsafe_cfg, executor), hermit::CommandLineException);
    EXPECT_FALSE(request_sent);
}

TEST(cu, forwards_text_and_binary_websocket_events)
{
    hermit::Config cfg;
    cfg.cu.host = "comfy-host";
    cfg.cu.port = "8188";
    cfg.cu.client_id = "client one";
    cfg.cu.event_count = 2;
    EXPECT_EQ(hermit::cu::MakeWebsocketTarget(cfg.cu), "/ws?clientId=client+one");
    cfg.cu.api_prefix = "api";
    EXPECT_EQ(hermit::cu::MakeWebsocketTarget(cfg.cu), "/api/ws?clientId=client+one");
    std::vector<std::string> output;
    const hermit::cu::WebsocketExecutor executor{ [](std::string_view host, std::string_view port, std::string_view target,
        const hermit::cu::WebsocketEventHandler& handler)
    {
        EXPECT_EQ(host, "comfy-host");
        EXPECT_EQ(port, "8188");
        EXPECT_EQ(target, "/api/ws?clientId=client+one");
        EXPECT_TRUE(handler(R"({"type":"progress","value":1})", false));
        EXPECT_FALSE(handler("abc", true));
    } };
    const hermit::cu::WebsocketEventWriter writer{ [&output](std::string_view message)
    {
        output.emplace_back(message);
    } };

    hermit::cu::ReceiveEvents(cfg, executor, writer);

    ASSERT_EQ(output.size(), 2);
    EXPECT_EQ(output[0], R"({"type":"progress","value":1})");
    const nlohmann::json binary_event{ nlohmann::json::parse(output[1]) };
    EXPECT_EQ(binary_event.at("type"), "binary");
    EXPECT_EQ(binary_event.at("data"), "YWJj");
}

TEST(cu, sends_and_receives_generic_websocket_frames)
{
    hermit::Config cfg;
    cfg.cu.host = "comfy-host";
    cfg.cu.port = "8188";
    cfg.cu.api_path = "/api/agent/events?cursor=latest";
    cfg.cu.api_websocket_token = "a&b";
    cfg.cu.api_user_id = "user_1";
    cfg.cu.api_headers = R"({"Authorization":"Bearer token"})";
    cfg.cu.api_websocket_messages = { R"({"type":"message","text":"hello"})" };
    cfg.cu.api_websocket_receive_count = 2;
    cfg.timeout_connect = 5;
    cfg.timeout_request = 10;
    std::vector<std::string> output;
    const hermit::public_api::WebsocketExecutor executor{ [](const hermit::public_api::HttpRequestData& request,
        const std::vector<std::string>& outgoing_messages, std::size_t receive_count,
        const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "comfy-host");
        EXPECT_EQ(request.port, "8188");
        EXPECT_EQ(request.target, "/api/agent/events?cursor=latest&token=a%26b");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 5 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 10 });
        EXPECT_EQ(request.headers.at("comfy-user"), "user_1");
        EXPECT_EQ(request.headers.at("Authorization"), "Bearer token");
        ASSERT_EQ(outgoing_messages.size(), 1U);
        EXPECT_EQ(nlohmann::json::parse(outgoing_messages[0]).at("text"), "hello");
        EXPECT_EQ(receive_count, 2U);
        EXPECT_TRUE(handler({ R"({"type":"ack"})", false }));
        EXPECT_TRUE(handler({ "abc", true }));
    } };
    const hermit::public_api::WebsocketMessageHandler writer{ [&output](const hermit::public_api::WebsocketMessage& message)
    {
        output.emplace_back(message.binary ? "binary" : message.data);
        return true;
    } };

    hermit::cu::PerformApiWebsocket(cfg, executor, writer);

    ASSERT_EQ(output.size(), 2U);
    EXPECT_EQ(output[0], R"({"type":"ack"})");
    EXPECT_EQ(output[1], "binary");
}

TEST(cu, rejects_invalid_generic_websocket_path_headers_and_frames)
{
    hermit::Config cfg;
    cfg.cu.api_path = "/api/agent";
    cfg.cu.api_websocket_receive_count = 1;
    const hermit::public_api::WebsocketExecutor executor{ [](const hermit::public_api::HttpRequestData&,
        const std::vector<std::string>&, std::size_t, const hermit::public_api::WebsocketMessageHandler&) {} };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const hermit::public_api::WebsocketMessage&) { return true; } };

    cfg.cu.api_path = "/api/%2e%2e/agent";
    EXPECT_THROW(hermit::cu::PerformApiWebsocket(cfg, executor, handler), std::invalid_argument);
    cfg.cu.api_path = "/api/agent";
    cfg.cu.api_headers = R"({"Sec-WebSocket-Key":"override"})";
    EXPECT_THROW(hermit::cu::PerformApiWebsocket(cfg, executor, handler), std::invalid_argument);
    cfg.cu.api_headers.clear();
    cfg.cu.api_websocket_messages = { "[]" };
    EXPECT_THROW(hermit::cu::PerformApiWebsocket(cfg, executor, handler), std::invalid_argument);
}
