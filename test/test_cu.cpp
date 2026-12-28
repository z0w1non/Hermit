#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <gmock/gmock.h>
#include <boost/exception/get_error_info.hpp>

#include "generation.hpp"
#include "errors.hpp"

TEST(cu, classifies_malformed_backend_responses_without_exposing_body)
{
    hermit::Config cfg;
    cfg.cu.api_action = "deploy-summary";
    const hermit::public_api::HttpExecutor executor{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, "secret invalid JSON", "application/json" };
    } };
    try
    {
        hermit::cu::ManageApi(cfg, executor);
        FAIL() << "Expected backend response failure";
    }
    catch (const hermit::CommandLineException& error)
    {
        const auto* origin = boost::get_error_info<hermit::error_info::Origin>(error);
        const auto* status = boost::get_error_info<hermit::error_info::FailureExitStatus>(error);
        ASSERT_NE(origin, nullptr);
        ASSERT_NE(status, nullptr);
        EXPECT_EQ(*origin, hermit::FailureOrigin::kBackendResponse);
        EXPECT_EQ(*status, 1);
        const auto* description = boost::get_error_info<hermit::error_info::Description>(error);
        ASSERT_NE(description, nullptr);
        EXPECT_EQ(description->find("secret"), std::string::npos);
    }
}

TEST(cu, rejects_duplicate_action_options_before_transport)
{
    hermit::Config cfg;
    cfg.cu.api_action = "settings-set";
    cfg.cu.api_options = R"({"theme":"first","\u0074heme":"second"})";
    const hermit::public_api::HttpExecutor executor{ [](const auto&) -> hermit::public_api::HttpResponseData
        { ADD_FAILURE() << "Unexpected HTTP request"; return {}; } };
    EXPECT_THROW(hermit::cu::ManageApi(cfg, executor), std::invalid_argument);
}

TEST(cu, multipart_helpers)
{
    const std::string boundary{ "boundary" };
    EXPECT_EQ(hermit::cu::MakeImageContentType(boundary), "multipart/form-data; boundary=boundary");
    const std::string body{ hermit::cu::MakeImageBody("data", "image.png", boundary, true) };
    EXPECT_THAT(body, testing::HasSubstr("image.png"));
    EXPECT_THAT(body, testing::HasSubstr("data"));
}

TEST(cu, asset_list_returns_one_page_without_following_cursor)
{
    hermit::Config cfg;
    cfg.cu.api_action = "asset-list";
    cfg.cu.api_options = R"({"after":"cursor/one","limit":5,"sort":"name"})";
    int calls{};
    const std::string page{ R"({"assets":[],"total":10,"has_more":true,"next_cursor":"cursor/two"})" };
    const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
    {
        ++calls;
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/assets?after=cursor/one&limit=5&sort=name");
        return hermit::public_api::HttpResponseData{ 200, page, "application/json" };
    } };
    EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), page);
    EXPECT_EQ(calls, 1);

    cfg.cu.api_options = R"({"after":"cursor","sort":"last_access_time"})";
    EXPECT_THROW(hermit::cu::ManageApi(cfg, executor), std::invalid_argument);
    EXPECT_EQ(calls, 1);
}

TEST(cu, manages_user_settings_get_and_set_contracts)
{
    hermit::Config cfg;
    cfg.cu.host = "comfy-host";
    cfg.cu.port = "8188";
    cfg.cu.api_action = "settings-get";
    cfg.cu.api_prefix = "api";
    cfg.cu.api_user_id = "user_1";
    const hermit::public_api::HttpExecutor get_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/settings/theme");
        EXPECT_EQ(request.headers.at("comfy-user"), "user_1");
        return hermit::public_api::HttpResponseData{ 200, R"("dark")", "application/json" };
    } };
    cfg.cu.api_setting_id = "theme";
    EXPECT_EQ(hermit::cu::ManageApi(cfg, get_executor), R"("dark")");

    cfg.cu.api_setting_id.clear();
    const hermit::public_api::HttpExecutor get_all_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/settings");
        return hermit::public_api::HttpResponseData{ 200, R"({"theme":"dark"})", "application/json" };
    } };
    EXPECT_EQ(hermit::cu::ManageApi(cfg, get_all_executor), R"({"theme":"dark"})");

    cfg.cu.api_action = "settings-set";
    cfg.cu.api_setting_id = "theme";
    cfg.cu.api_options = R"(["compact",true])";
    const hermit::public_api::HttpExecutor set_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/settings/theme");
        EXPECT_EQ(request.body, R"(["compact",true])");
        EXPECT_EQ(request.content_type, "application/json");
        return hermit::public_api::HttpResponseData{ 200, "", "" };
    } };
    EXPECT_TRUE(hermit::cu::ManageApi(cfg, set_executor).empty());

    cfg.cu.api_setting_id.clear();
    cfg.cu.api_options = R"({"theme":"dark"})";
    const hermit::public_api::HttpExecutor merge_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/settings");
        EXPECT_EQ(request.body, R"({"theme":"dark"})");
        EXPECT_EQ(request.content_type, "application/json");
        return hermit::public_api::HttpResponseData{ 200, "", "" };
    } };
    EXPECT_TRUE(hermit::cu::ManageApi(cfg, merge_executor).empty());
}

TEST(cu, retrieves_global_subgraph_and_node_replacement_catalogs)
{
    hermit::Config cfg;
    cfg.cu.host = "comfy-host";
    cfg.cu.port = "8188";
    cfg.cu.api_prefix = "api";
    cfg.cu.api_action = "subgraphs";
    const hermit::public_api::HttpExecutor list_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/global_subgraphs");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"subgraph-1":{"source":"templates","name":"example","info":{"node_pack":"comfyui"}}})", "application/json" };
    } };
    EXPECT_THAT(hermit::cu::ManageApi(cfg, list_executor), testing::HasSubstr("\"subgraph-1\""));

    cfg.cu.api_action = "subgraph";
    cfg.cu.api_subgraph_id = "subgraph/one";
    const hermit::public_api::HttpExecutor detail_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/global_subgraphs/subgraph%2Fone");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"source":"templates","name":"example","info":{"node_pack":"comfyui"},"data":"{}"})", "application/json" };
    } };
    EXPECT_THAT(hermit::cu::ManageApi(cfg, detail_executor), testing::HasSubstr("\"data\":\"{}\""));

    cfg.cu.api_subgraph_id = "missing";
    const hermit::public_api::HttpExecutor missing_detail_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/global_subgraphs/missing");
        return hermit::public_api::HttpResponseData{ 200, "null", "application/json" };
    } };
    EXPECT_EQ(hermit::cu::ManageApi(cfg, missing_detail_executor), "null");

    cfg.cu.api_action = "node-replacements";
    cfg.cu.api_subgraph_id.clear();
    const hermit::public_api::HttpExecutor replacements_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/node_replacements");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"OldNode":[{"old_node_id":"OldNode","new_node_id":"NewNode","input_mapping":[]}]})", "application/json" };
    } };
    EXPECT_THAT(hermit::cu::ManageApi(cfg, replacements_executor), testing::HasSubstr("\"new_node_id\":\"NewNode\""));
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

TEST(cu, gets_asset_metadata_and_validates_asset_schema)
{
    hermit::Config cfg;
    cfg.cu.host = "comfy-host";
    cfg.cu.port = "8188";
    cfg.cu.api_action = "asset-get";
    cfg.cu.api_asset_id = "01234567-89ab-cdef-0123-456789abcdef";
    const std::string response{ R"({"id":"01234567-89ab-cdef-0123-456789abcdef","name":"model.safetensors","created_at":"2026-12-02T00:00:00Z","updated_at":"2026-12-03T00:00:00Z","tags":["models","model_type:checkpoints"],"user_metadata":{"source":"hermit"},"size":42,"is_immutable":false,"metadata":{"format":"safetensors"},"hash":"blake3:0123456789abcdef"})" };
    const hermit::public_api::HttpExecutor executor{ [&cfg, &response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.host, "comfy-host");
        EXPECT_EQ(request.port, "8188");
        EXPECT_EQ(request.target, "/api/assets/" + cfg.cu.api_asset_id);
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, response, "application/json" };
    } };

    EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), response);
}

TEST(cu, rejects_malformed_asset_ids_before_sending_requests)
{
    const std::vector<std::string> invalid_ids{
        "", "0123456789abcdef0123456789abcdef", "01234567-89ab-cdef-0123-456789abcdeg",
        "01234567_89ab-cdef-0123-456789abcdef", "01234567-89ab-cdef-0123-456789abcdef0" };
    for (const std::string& asset_id : invalid_ids)
    {
        hermit::Config cfg;
        cfg.cu.api_action = "asset-get";
        cfg.cu.api_asset_id = asset_id;
        bool request_sent{};
        const hermit::public_api::HttpExecutor executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
        {
            request_sent = true;
            return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
        } };

        EXPECT_THROW(hermit::cu::ManageApi(cfg, executor), std::invalid_argument) << asset_id;
        EXPECT_FALSE(request_sent) << asset_id;
    }
}

TEST(cu, checks_asset_hash_existence_with_head_status_contract)
{
    const std::string canonical_hash{ "blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef" };
    for (const auto& [status_code, expected] : std::vector<std::pair<int, std::string>>
        { { 200, R"({"exists":true})" }, { 404, R"({"exists":false})" } })
    {
        hermit::Config cfg;
        cfg.cu.api_action = "asset-hash-exists";
        cfg.cu.api_asset_hash = " BLAKE3:0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF ";
        const hermit::public_api::HttpExecutor executor{ [status_code](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kHead);
            EXPECT_EQ(request.target, "/api/assets/hash/blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
            EXPECT_TRUE(request.body.empty());
            return hermit::public_api::HttpResponseData{ status_code, "" };
        } };
        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), expected);
    }

    hermit::Config invalid_cfg;
    invalid_cfg.cu.api_action = "asset-hash-exists";
    const std::vector<std::string> invalid_hashes
    {
        "",
        "sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
        "blake3:0123456789abcdef",
        "blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdeg"
    };
    for (const std::string& hash : invalid_hashes)
    {
        invalid_cfg.cu.api_asset_hash = hash;
        bool request_sent{};
        const hermit::public_api::HttpExecutor unused_executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
        {
            request_sent = true;
            return hermit::public_api::HttpResponseData{ 200, "" };
        } };
        EXPECT_THROW(hermit::cu::ManageApi(invalid_cfg, unused_executor), std::invalid_argument) << hash;
        EXPECT_FALSE(request_sent) << hash;
    }

    invalid_cfg.cu.api_asset_hash = canonical_hash;
    const std::vector<hermit::public_api::HttpResponseData> invalid_responses
    {
        { 404, "unexpected" }, { 200, "unexpected" }, { 204, "" }
    };
    for (const auto& invalid_response : invalid_responses)
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return invalid_response;
        } };
        EXPECT_THROW(hermit::cu::ManageApi(invalid_cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(cu, creates_asset_reference_from_hash_with_json_contract)
{
    hermit::Config cfg;
    cfg.cu.api_action = "asset-create-from-hash";
    cfg.cu.api_options = R"({"hash":" BLAKE3:0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF ","name":"existing-image","tags":[" output ","output"],"user_metadata":{"source":"hermit"},"mime_type":"image/png"})";
    const std::string response{ R"({"id":"asset-id","name":"existing-image","created_new":false,"created_at":"2026-12-04T00:00:00Z","updated_at":"2026-12-04T00:00:00Z","tags":["output"],"user_metadata":{"source":"hermit"}})" };
    const hermit::public_api::HttpExecutor executor{ [&response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/assets/from-hash");
        EXPECT_TRUE(request.content_type.empty());
        const nlohmann::json sent = nlohmann::json::parse(request.body);
        EXPECT_EQ(sent.at("hash"), "blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
        EXPECT_EQ(sent.at("tags"), nlohmann::json::array({ "output" }));
        return hermit::public_api::HttpResponseData{ 201, response, "application/json" };
    } };
    EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), response);

    const std::vector<std::string> invalid_options
    {
        R"({"tags":["output"]})",
        R"({"hash":"sha256:0123456789abcdef"})",
        R"({"hash":"blake3:0123456789abcdef","unknown":true})",
        R"({"hash":"blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","tags":[1]})",
        R"({"hash":"blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef","user_metadata":[]})"
    };
    for (const std::string& options : invalid_options)
    {
        cfg.cu.api_options = options;
        bool request_sent{};
        const hermit::public_api::HttpExecutor unused_executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
        {
            request_sent = true;
            return hermit::public_api::HttpResponseData{ 201, "{}" };
        } };
        EXPECT_THROW(hermit::cu::ManageApi(cfg, unused_executor), std::invalid_argument) << options;
        EXPECT_FALSE(request_sent) << options;
    }

    cfg.cu.api_options = R"({"hash":"blake3:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"})";
    const hermit::public_api::HttpExecutor invalid_status_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"asset-id","name":"asset","created_new":false,"created_at":"now","updated_at":"now","tags":[],"user_metadata":{}})", "application/json" };
    } };
    EXPECT_THROW(hermit::cu::ManageApi(cfg, invalid_status_executor), hermit::CommandLineException);
}

TEST(cu, updates_asset_metadata_and_rejects_invalid_update_fields)
{
    hermit::Config cfg;
    cfg.cu.api_action = "asset-update";
    cfg.cu.api_asset_id = "01234567-89ab-cdef-0123-456789abcdef";
    cfg.cu.api_options = R"({"name":"renamed","user_metadata":{"source":"hermit"},"preview_id":null})";
    const std::string response{ R"({"id":"01234567-89ab-cdef-0123-456789abcdef","name":"renamed","created_at":"2026-12-04T00:00:00Z","updated_at":"2026-12-04T00:01:00Z","tags":["output"],"user_metadata":{"source":"hermit"}})" };
    const hermit::public_api::HttpExecutor executor{ [&response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPut);
        EXPECT_EQ(request.target, "/api/assets/01234567-89ab-cdef-0123-456789abcdef");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(R"({"name":"renamed","user_metadata":{"source":"hermit"},"preview_id":null})"));
        return hermit::public_api::HttpResponseData{ 200, response, "application/json" };
    } };
    EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), response);

    const std::vector<std::string> invalid_options
    {
        "{}",
        R"({"unknown":true})",
        R"({"name":null,"preview_id":null})",
        R"({"user_metadata":[]})",
        R"({"preview_id":"01234567-89ab-cdef-0123-456789abcdef"})"
    };
    for (const std::string& options : invalid_options)
    {
        cfg.cu.api_options = options;
        bool request_sent{};
        const hermit::public_api::HttpExecutor unused_executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
        {
            request_sent = true;
            return hermit::public_api::HttpResponseData{ 200, "{}" };
        } };
        EXPECT_THROW(hermit::cu::ManageApi(cfg, unused_executor), std::invalid_argument) << options;
        EXPECT_FALSE(request_sent) << options;
    }

    cfg.cu.api_options = R"({"name":"renamed"})";
    const hermit::public_api::HttpExecutor invalid_response_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"asset-id"})", "application/json" };
    } };
    EXPECT_THROW(hermit::cu::ManageApi(cfg, invalid_response_executor), hermit::CommandLineException);
}

TEST(cu, deletes_assets_only_after_an_empty_no_content_response)
{
    hermit::Config cfg;
    cfg.cu.api_action = "asset-delete";
    cfg.cu.api_asset_id = "01234567-89ab-cdef-0123-456789abcdef";
    const hermit::public_api::HttpExecutor executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kDelete);
        EXPECT_EQ(request.target, "/api/assets/01234567-89ab-cdef-0123-456789abcdef");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 204, "" };
    } };
    EXPECT_TRUE(hermit::cu::ManageApi(cfg, executor).empty());

    const std::vector<hermit::public_api::HttpResponseData> invalid_responses
    {
        { 200, "" }, { 204, "unexpected" }
    };
    for (const auto& invalid_response : invalid_responses)
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return invalid_response;
        } };
        EXPECT_THROW(hermit::cu::ManageApi(cfg, invalid_executor), hermit::CommandLineException);
    }
}

TEST(cu, mutates_asset_tags_with_typed_add_and_remove_contracts)
{
    const std::string asset_path{ "/api/assets/01234567-89ab-cdef-0123-456789abcdef/tags" };
    const std::vector<std::pair<std::string, hermit::public_api::HttpMethod>> operations
    {
        { "asset-tags-add", hermit::public_api::HttpMethod::kPost },
        { "asset-tags-remove", hermit::public_api::HttpMethod::kDelete }
    };
    for (const auto& [action, expected_method] : operations)
    {
        hermit::Config cfg;
        cfg.cu.api_action = action;
        cfg.cu.api_asset_id = "01234567-89ab-cdef-0123-456789abcdef";
        cfg.cu.api_options = R"({"tags":[" favorite ","favorite","project:demo"]})";
        const std::string response = action == "asset-tags-add"
            ? R"({"added":["favorite","project:demo"],"already_present":[],"total_tags":["output","favorite","project:demo"]})"
            : R"({"removed":["favorite"],"not_present":["project:demo"],"total_tags":["output"],"protected":[]})";
        const hermit::public_api::HttpExecutor executor{ [&asset_path, &expected_method, action, &response](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, expected_method);
            EXPECT_EQ(request.target, asset_path);
            const nlohmann::json sent = nlohmann::json::parse(request.body);
            EXPECT_EQ(sent.at("tags"), nlohmann::json::array({ "favorite", "project:demo" }));
            return hermit::public_api::HttpResponseData{ 200, response, "application/json" };
        } };
        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), response);

        for (const std::string& invalid_options : std::vector<std::string>
            { R"({"tags":[]})", R"({"tags":["preview"]})", R"({"tags":["missing"]})", R"({"tags":[1]})", R"({"other":[]})" })
        {
            cfg.cu.api_options = invalid_options;
            bool request_sent{};
            const hermit::public_api::HttpExecutor unused_executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
            {
                request_sent = true;
                return hermit::public_api::HttpResponseData{ 200, "{}" };
            } };
            EXPECT_THROW(hermit::cu::ManageApi(cfg, unused_executor), std::invalid_argument) << invalid_options;
            EXPECT_FALSE(request_sent) << invalid_options;
        }

        cfg.cu.api_options = R"({"tags":["favorite"]})";
        const hermit::public_api::HttpExecutor invalid_response_executor{ [action](const hermit::public_api::HttpRequestData&)
        {
            const std::string invalid_response = action == "asset-tags-add"
                ? R"({"added":[],"already_present":[]})" : R"({"removed":[],"not_present":[],"total_tags":[]})";
            return hermit::public_api::HttpResponseData{ 200, invalid_response, "application/json" };
        } };
        EXPECT_THROW(hermit::cu::ManageApi(cfg, invalid_response_executor), hermit::CommandLineException);
    }
}

TEST(cu, scans_and_prunes_assets_with_typed_contracts)
{
    hermit::Config cfg;
    cfg.cu.api_action = "asset-seed";
    cfg.cu.api_options = R"({"roots":["output","models"],"wait":true})";
    const std::string completed_response{ R"({"status":"completed","progress":{"scanned":12,"total":12,"created":2,"skipped":10},"errors":[]})" };
    const hermit::public_api::HttpExecutor wait_executor{ [&completed_response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/assets/seed?wait=true");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(R"({"roots":["output","models"]})"));
        return hermit::public_api::HttpResponseData{ 200, completed_response, "application/json" };
    } };
    EXPECT_EQ(hermit::cu::ManageApi(cfg, wait_executor), completed_response);

    cfg.cu.api_options = R"({"roots":["output"]})";
    const hermit::public_api::HttpExecutor start_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, "/api/assets/seed");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(R"({"roots":["output"]})"));
        return hermit::public_api::HttpResponseData{ 202, R"({"status":"started"})", "application/json" };
    } };
    EXPECT_EQ(hermit::cu::ManageApi(cfg, start_executor), R"({"status":"started"})");

    const std::vector<std::string> invalid_seed_options
    {
        R"({"roots":[]})", R"({"roots":["unknown"]})", R"({"roots":["output","output"]})",
        R"({"roots":[1]})", R"({"wait":"true"})", R"({"unexpected":true})"
    };
    for (const std::string& options : invalid_seed_options)
    {
        cfg.cu.api_options = options;
        bool request_sent{};
        const hermit::public_api::HttpExecutor unused_executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
        {
            request_sent = true;
            return hermit::public_api::HttpResponseData{ 202, R"({"status":"started"})" };
        } };
        EXPECT_THROW(hermit::cu::ManageApi(cfg, unused_executor), std::invalid_argument) << options;
        EXPECT_FALSE(request_sent) << options;
    }

    struct OperationCase
    {
        std::string action;
        hermit::public_api::HttpMethod method;
        std::string target;
        std::string response;
    };
    const std::vector<OperationCase> operations
    {
        { "asset-seed-status", hermit::public_api::HttpMethod::kGet, "/api/assets/seed/status",
            R"({"state":"running","progress":{"scanned":5,"total":10,"created":1,"skipped":4},"errors":[]})" },
        { "asset-seed-status", hermit::public_api::HttpMethod::kGet, "/api/assets/seed/status", R"({"state":"idle","errors":[]})" },
        { "asset-seed-cancel", hermit::public_api::HttpMethod::kPost, "/api/assets/seed/cancel", R"({"status":"idle"})" },
        { "asset-prune", hermit::public_api::HttpMethod::kPost, "/api/assets/prune", R"({"status":"completed","marked":3})" }
    };
    for (const OperationCase& operation : operations)
    {
        cfg.cu.api_action = operation.action;
        cfg.cu.api_options.clear();
        const hermit::public_api::HttpExecutor executor{ [&operation](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, operation.method);
            EXPECT_EQ(request.target, operation.target);
            EXPECT_TRUE(request.body.empty());
            return hermit::public_api::HttpResponseData{ 200, operation.response, "application/json" };
        } };
        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), operation.response);
    }

    const std::vector<std::pair<std::string, std::string>> malformed_responses
    {
        { "asset-seed-status", R"({"state":1,"progress":null,"errors":[]})" },
        { "asset-seed-cancel", R"({"status":"running"})" },
        { "asset-prune", R"({"status":"completed","marked":-1})" }
    };
    for (const auto& [action, response] : malformed_responses)
    {
        cfg.cu.api_action = action;
        const hermit::public_api::HttpExecutor invalid_executor{ [&response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response, "application/json" };
        } };
        EXPECT_THROW(hermit::cu::ManageApi(cfg, invalid_executor), hermit::CommandLineException) << action;
    }
}

TEST(cu, rejects_malformed_asset_detail_schema)
{
    hermit::Config cfg;
    cfg.cu.api_action = "asset-get";
    cfg.cu.api_asset_id = "01234567-89ab-cdef-0123-456789abcdef";
    const std::vector<std::string> responses
    {
        R"({"id":"asset-id","name":"model.safetensors","created_at":"now","updated_at":"now","tags":[1],"user_metadata":{}})",
        R"({"id":"asset-id","name":"model.safetensors","created_at":"now","updated_at":"now","tags":[],"user_metadata":{},"size":-1})",
        R"({"id":"asset-id","name":"model.safetensors","created_at":"now","updated_at":"now","tags":[],"user_metadata":{},"is_immutable":"false"})",
        R"({"id":"asset-id","name":"model.safetensors","created_at":"now","updated_at":"now","tags":[],"user_metadata":{},"metadata":[]})"
    };
    for (const std::string& response : responses)
    {
        const hermit::public_api::HttpExecutor executor{ [&response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, response, "application/json" };
        } };
        EXPECT_THROW(hermit::cu::ManageApi(cfg, executor), hermit::CommandLineException);
    }
}

TEST(cu, downloads_asset_content_as_binary_with_safe_disposition)
{
    struct DownloadCase
    {
        std::string options;
        std::string target;
    };
    const std::vector<DownloadCase> cases
    {
        { "", "/api/assets/01234567-89ab-cdef-0123-456789abcdef/content" },
        { R"({"disposition":" Inline "})", "/api/assets/01234567-89ab-cdef-0123-456789abcdef/content?disposition=inline" },
        { R"({"disposition":"document"})", "/api/assets/01234567-89ab-cdef-0123-456789abcdef/content?disposition=attachment" }
    };
    const std::string binary{ '\0', static_cast<char>(0xFF), 'A' };
    for (const DownloadCase& test_case : cases)
    {
        hermit::Config cfg;
        cfg.cu.api_action = "asset-content";
        cfg.cu.api_asset_id = "01234567-89ab-cdef-0123-456789abcdef";
        cfg.cu.api_options = test_case.options;
        const hermit::public_api::HttpExecutor executor{ [&test_case, &binary](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, test_case.target);
            EXPECT_TRUE(request.body.empty());
            return hermit::public_api::HttpResponseData{ 200, binary, "application/octet-stream" };
        } };
        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), binary);
        EXPECT_TRUE(hermit::cu::ApiReturnsBinary(cfg.cu));
    }

    hermit::Config invalid_cfg;
    invalid_cfg.cu.api_action = "asset-content";
    invalid_cfg.cu.api_asset_id = "01234567-89ab-cdef-0123-456789abcdef";
    invalid_cfg.cu.api_options = R"({"disposition":true})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid asset content options must be rejected before sending a request";
        return hermit::public_api::HttpResponseData{ 200, "" };
    } };
    EXPECT_THROW(hermit::cu::ManageApi(invalid_cfg, unused_executor), std::invalid_argument);

    invalid_cfg.cu.api_options = R"({"filename":"unexpected"})";
    EXPECT_THROW(hermit::cu::ManageApi(invalid_cfg, unused_executor), std::invalid_argument);

    const hermit::public_api::HttpExecutor no_content_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 204, "" };
    } };
    invalid_cfg.cu.api_options.clear();
    EXPECT_THROW(hermit::cu::ManageApi(invalid_cfg, no_content_executor), hermit::CommandLineException);
}

TEST(cu, lists_asset_tags_with_validated_filters_and_response)
{
    hermit::Config cfg;
    cfg.cu.api_action = "asset-tags";
    cfg.cu.api_options = R"({"prefix":" model type ","limit":25,"offset":50,"order":"name_asc","include_zero":false})";
    cfg.http_headers = R"({"X-Proxy-Token":"asset-api"})";
    const std::string response{ R"({"tags":[{"name":"model_type:checkpoints","count":12},{"name":"model_type:loras","count":3}],"total":2,"has_more":false})" };
    const hermit::public_api::HttpExecutor executor{ [&response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/tags?include_zero=false&limit=25&offset=50&order=name_asc&prefix=model+type");
        EXPECT_TRUE(request.body.empty());
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "asset-api");
        return hermit::public_api::HttpResponseData{ 200, response, "application/json" };
    } };
    EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), response);

    const std::vector<std::string> invalid_options
    {
        R"({"unknown":true})",
        R"({"limit":0})",
        R"({"offset":10000001})",
        R"({"order":"count_asc"})",
        R"({"include_zero":"false"})"
    };
    for (const std::string& options : invalid_options)
    {
        cfg.cu.api_options = options;
        bool request_sent{};
        const hermit::public_api::HttpExecutor unused_executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
        {
            request_sent = true;
            return hermit::public_api::HttpResponseData{ 200, "{}" };
        } };
        EXPECT_THROW(hermit::cu::ManageApi(cfg, unused_executor), std::invalid_argument) << options;
        EXPECT_FALSE(request_sent) << options;
    }

    cfg.cu.api_options.clear();
    const std::vector<std::string> invalid_responses
    {
        R"({"tags":[],"total":-1,"has_more":false})",
        R"({"tags":[{"name":"model_type:x","count":-1}],"total":1,"has_more":false})",
        R"({"tags":[{"name":"","count":1}],"total":1,"has_more":false})",
        R"({"tags":[],"total":0,"has_more":"false"})"
    };
    for (const std::string& invalid_response : invalid_responses)
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_response, "application/json" };
        } };
        EXPECT_THROW(hermit::cu::ManageApi(cfg, invalid_executor), hermit::CommandLineException) << invalid_response;
    }
}

TEST(cu, refines_asset_tags_with_repeated_filters_and_validates_histogram)
{
    hermit::Config cfg;
    cfg.cu.api_action = "asset-tags-refine";
    cfg.cu.api_options = R"({"tags_all":[" output "],"tags_any":"model_type:checkpoints,model_type:loras","name_contains":"model","limit":40})";
    const std::string response{ R"({"tag_counts":{"output":8,"model_type:checkpoints":3}})" };
    const hermit::public_api::HttpExecutor executor{ [&response](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/assets/tags/refine?limit=40&name_contains=model&tags_all=output&tags_any=model_type:checkpoints&tags_any=model_type:loras");
        EXPECT_TRUE(request.body.empty());
        return hermit::public_api::HttpResponseData{ 200, response, "application/json" };
    } };
    EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), response);

    const std::vector<std::string> invalid_options
    {
        R"({"unknown":true})",
        R"({"limit":1001})",
        R"({"tags_any":["output",1]})",
        R"({"include_tags":["output"],"tags_all":["input"]})",
        R"({"exclude_tags":["input"],"tags_none":["output"]})"
    };
    for (const std::string& options : invalid_options)
    {
        cfg.cu.api_options = options;
        bool request_sent{};
        const hermit::public_api::HttpExecutor unused_executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
        {
            request_sent = true;
            return hermit::public_api::HttpResponseData{ 200, "{}" };
        } };
        EXPECT_THROW(hermit::cu::ManageApi(cfg, unused_executor), std::invalid_argument) << options;
        EXPECT_FALSE(request_sent) << options;
    }

    cfg.cu.api_options.clear();
    const std::vector<std::string> invalid_responses
    {
        R"({"tags":{}})",
        R"({"tag_counts":[]})",
        R"({"tag_counts":{"":1}})",
        R"({"tag_counts":{"output":-1}})",
        R"({"tag_counts":{"output":"8"}})"
    };
    for (const std::string& invalid_response : invalid_responses)
    {
        const hermit::public_api::HttpExecutor invalid_executor{ [&invalid_response](const hermit::public_api::HttpRequestData&)
        {
            return hermit::public_api::HttpResponseData{ 200, invalid_response, "application/json" };
        } };
        EXPECT_THROW(hermit::cu::ManageApi(cfg, invalid_executor), hermit::CommandLineException) << invalid_response;
    }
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
    EXPECT_THROW(hermit::cu::ManageApi(cfg, executor, reader), hermit::CommandLineException);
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
        cfg.cu.api_user_id = "upload_user-1";
        cfg.http_headers = R"({"X-Proxy-Token":"comfyui"})";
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
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "comfyui");
            EXPECT_EQ(request.headers.at("comfy-user"), "upload_user-1");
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

    cfg.cu.api_user_id = "invalid/user";
    bool file_read{};
    const hermit::filesystem::FileReader unused_reader{ [&file_read](const std::filesystem::path&, std::ios_base::openmode)
    {
        file_read = true;
        return std::string{ "image" };
    } };
    EXPECT_THROW(hermit::cu::ManageApi(cfg, executor, unused_reader), hermit::CommandLineException);
    EXPECT_FALSE(file_read);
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

TEST(cu, rejects_duplicate_prompt_id_without_polling)
{
    hermit::Config cfg;
    int calls{};
    const hermit::public_api::HttpExecutor executor{ [&](const auto&)
    {
        ++calls;
        return hermit::public_api::HttpResponseData{ 200, R"({"prompt_id":"wrong","prompt_id":"prompt-1"})", "application/json" };
    } };
    EXPECT_THROW(hermit::cu::SendRequest(cfg, "{}", executor), std::invalid_argument);
    EXPECT_EQ(calls, 1);
}

TEST(cu, history_polling_stops_on_completion_failure_and_limit)
{
    hermit::Config cfg;
    cfg.timeout_request = 2;
    int calls{};
    int waits{};
    std::chrono::steady_clock::time_point now{};
    const hermit::cu::HistoryClock clock{ [&] { return now; } };
    const hermit::cu::WaitFunction wait{ [&](auto duration)
        { EXPECT_GT(duration.count(), 0); EXPECT_LE(duration.count(), 1000); ++waits; now += duration; } };
    const auto run = [&](const std::string& body)
    {
        calls = 0;
        waits = 0;
        now = {};
        const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
        {
            ++calls;
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, "/history/prompt-1");
            EXPECT_EQ(request.options.request_timeout, std::chrono::milliseconds{ 1000 });
            EXPECT_GT(request.options.connect_timeout.count(), 0);
            EXPECT_LE(request.options.connect_timeout, request.options.request_timeout);
            now += std::chrono::milliseconds{ 500 };
            return hermit::public_api::HttpResponseData{ 200, body, "application/json" };
        } };
        EXPECT_ANY_THROW(hermit::cu::ReceiveGeneratedFileInfo(cfg, "prompt-1", executor, wait, clock));
    };
    run("{}");
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(waits, 2);
    run(R"({"prompt-1":{"status":{"status_str":"error"}}})");
    EXPECT_EQ(calls, 1);
    for (const std::string body : {
        R"({"prompt-1":{"status":{"status_str":"unknown","completed":true},"outputs":{"1":{"images":[{"filename":"a.png","type":"output"}]}}}})",
        R"({"prompt-1":{"status":{"status_str":1},"outputs":{"1":{"images":[{"filename":"a.png","type":"output"}]}}}})",
        R"({"prompt-1":{"status":{"status_str":"success","completed":"true"},"outputs":{}}})",
        R"({"prompt-1":{"status":"success","outputs":{}}})" })
    {
        run(body);
        EXPECT_EQ(calls, 1);
    }
    run(R"({"prompt-1":{"status":{"status_str":"success","completed":true},"outputs":{}}})");
    EXPECT_EQ(calls, 1);
    run(R"({"prompt-1":{"status":{"status_str":"error","status_str":"success"},"outputs":{"node":{"images":[{"filename":"a.png","type":"output"}]}}}})");
    EXPECT_EQ(calls, 1);
    run(R"({"prompt-1":{},"prompt-1":{"outputs":{"node":{"images":[{"filename":"a.png","type":"output"}]}}}})");
    EXPECT_EQ(calls, 1);
    run("[]");
    EXPECT_EQ(calls, 1);
}

TEST(cu, history_polling_rejects_unsafe_ids_before_any_io)
{
    hermit::Config cfg;
    int calls{};
    const hermit::public_api::HttpExecutor executor{ [&](const auto&)
    {
        ++calls;
        return hermit::public_api::HttpResponseData{};
    } };
    const hermit::cu::WaitFunction wait{ [&](auto) { ++calls; } };
    for (const std::string_view id : { "", "..", "a/../b", "a\\b", "a\nb" })
        EXPECT_THROW(hermit::cu::ReceiveGeneratedFileInfo(cfg, id, executor, wait), std::invalid_argument);
    EXPECT_EQ(calls, 0);
}

TEST(cu, history_polling_stops_on_permission_failure)
{
    hermit::Config cfg;
    int calls{};
    const hermit::cu::WaitFunction wait{ [](auto) {} };
    const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
    {
        ++calls;
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        return hermit::public_api::HttpResponseData{ 403, "", "application/json" };
    } };
    EXPECT_ANY_THROW(hermit::cu::ReceiveGeneratedFileInfo(cfg, "prompt-1", executor, wait));
    EXPECT_EQ(calls, 1);
}

TEST(cu, history_polling_caps_connect_timeout_to_fractional_remaining_budget)
{
    hermit::Config cfg;
    cfg.timeout_request = 3;
    cfg.timeout_connect = 30;
    std::chrono::steady_clock::time_point now{};
    const hermit::cu::HistoryClock clock{ [&] { return now; } };
    const hermit::cu::WaitFunction wait{ [&](auto duration) { now += duration; } };
    int calls{};
    const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
    {
        ++calls;
        if (calls == 1)
        {
            EXPECT_EQ(request.options.request_timeout, std::chrono::milliseconds{ 2000 });
            now += std::chrono::milliseconds{ 750 };
        }
        else
        {
            EXPECT_EQ(request.options.request_timeout, std::chrono::milliseconds{ 250 });
            now += std::chrono::milliseconds{ 250 };
        }
        EXPECT_EQ(request.options.connect_timeout, request.options.request_timeout);
        return hermit::public_api::HttpResponseData{ 200, "{}", "application/json" };
    } };
    EXPECT_ANY_THROW(hermit::cu::ReceiveGeneratedFileInfo(cfg, "prompt-1", executor, wait, clock));
    EXPECT_EQ(calls, 2);
}

TEST(cu, forwards_proxy_headers_to_history_and_generated_output)
{
    hermit::Config cfg;
    cfg.cu.host = "localhost";
    cfg.cu.port = "8188";
    cfg.cu.output_directory = "generated";
    cfg.http_headers = R"({"X-Proxy-Token":"comfyui"})";
    int request_count{};
    const hermit::public_api::HttpExecutor executor{ [&request_count](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "comfyui");
        ++request_count;
        if (request.target.starts_with("/history/"))
            return hermit::public_api::HttpResponseData{ 200,
                R"({"prompt-1":{"outputs":{"node":{"images":[{"filename":"image.png","type":"output"}]}}}})",
                "application/json" };
        EXPECT_THAT(request.target, testing::HasSubstr("filename=image.png"));
        return hermit::public_api::HttpResponseData{ 200, "image-bytes", "image/png", true };
    } };
    const hermit::cu::WaitFunction wait{ [](std::chrono::milliseconds) {} };
    const auto files{ hermit::cu::ReceiveGeneratedFileInfo(cfg, "prompt-1", executor, wait) };
    std::string stored;
    const hermit::public_api::BinaryStorage storage{ [&stored](std::string_view, std::string_view data) { stored = data; } };
    hermit::cu::WriteGeneratedFiles(cfg, files, executor, storage);
    EXPECT_EQ(request_count, 2);
    EXPECT_EQ(stored, "image-bytes");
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
        EXPECT_THAT(request.target(), testing::StartsWith("/view?"));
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
    cfg.ctx.set("escape", std::string{ "../../outside" });
    const std::vector<std::string> invalid_subfolders{ "../../outside", std::filesystem::temp_directory_path().string(), "{{escape}}" };
    for (const std::string& subfolder : invalid_subfolders)
    {
        const std::vector<hermit::cu::GeneratedFileInfo> files{ { "image.png", subfolder, "output" } };
        bool request_called{};
        const hermit::Tcp::RequestExecutor executor{ [&request_called](std::string_view, std::string_view, const hermit::Tcp::Request&)
        {
            request_called = true;
            return hermit::Tcp::Response{};
        } };
        const hermit::public_api::BinaryStorage stored{ [](std::string_view, std::string_view) {} };

        EXPECT_THROW(hermit::cu::WriteGeneratedFiles(cfg, files, executor, stored), hermit::ComfyUiGenerationException) << subfolder;
        EXPECT_FALSE(request_called) << subfolder;
    }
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
        { "jobs-cancel", hermit::public_api::HttpMethod::kPost, "/api/jobs/cancel", "", "", R"({"job_ids":["01234567-89ab-cdef-0123-456789abcdef","11234567-89ab-cdef-0123-456789abcdef"]})", R"({"job_ids":["01234567-89ab-cdef-0123-456789abcdef","11234567-89ab-cdef-0123-456789abcdef"]})", "" }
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

TEST(cu, forwards_frontend_static_route_families_without_api_prefix)
{
    struct RequestCase
    {
        std::string method;
        hermit::public_api::HttpMethod expected_method;
        std::string path;
        std::string response;
    };
    const std::string binary_response{ '\0', static_cast<char>(0xFF), 'C', 'U' };
    const std::vector<RequestCase> cases
    {
        { "GET", hermit::public_api::HttpMethod::kGet, "/user.css", "body { color: red; }" },
        { "HEAD", hermit::public_api::HttpMethod::kHead, "/extensions/example-node/assets/plugin.js", "" },
        { "GET", hermit::public_api::HttpMethod::kGet, "/templates/example-node/workflow.json", R"({"nodes":[]})" },
        { "GET", hermit::public_api::HttpMethod::kGet, "/docs/index.html", "<!doctype html>" },
        { "GET", hermit::public_api::HttpMethod::kGet, "/scripts/app.js", binary_response }
    };

    for (const RequestCase& test_case : cases)
    {
        hermit::Config cfg;
        cfg.cu.host = "comfy-host";
        cfg.cu.port = "8188";
        cfg.cu.api_action = "request";
        cfg.cu.api_method = test_case.method;
        cfg.cu.api_path = test_case.path;
        cfg.cu.api_prefix = "legacy";
        cfg.cu.api_raw_response = true;
        const hermit::public_api::HttpExecutor executor{ [&test_case](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, test_case.expected_method);
            EXPECT_EQ(request.host, "comfy-host");
            EXPECT_EQ(request.port, "8188");
            EXPECT_EQ(request.target, test_case.path);
            return hermit::public_api::HttpResponseData{ 200, test_case.response, "application/octet-stream" };
        } };

        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), test_case.response) << test_case.path;
        EXPECT_TRUE(hermit::cu::ApiReturnsBinary(cfg.cu)) << test_case.path;
    }
}

TEST(cu, forwards_custom_node_route_methods_and_raw_bodies)
{
    const std::string multipart_body{
        "--node-boundary\r\n"
        "Content-Disposition: form-data; name=\"message\"\r\n\r\n"
        "hello from custom node\r\n"
        "--node-boundary--\r\n" };
    hermit::Config cfg;
    cfg.cu.host = "comfy-host";
    cfg.cu.port = "8188";
    cfg.cu.api_action = "request";
    cfg.cu.api_method = "POST";
    cfg.cu.api_path = "/example-node/submit";
    cfg.cu.api_body_file = "custom-node-form.bin";
    cfg.cu.api_content_type = "multipart/form-data; boundary=node-boundary";
    cfg.cu.api_prefix = "legacy";
    cfg.http_headers = R"({"X-Node-Token":"node-token"})";
    cfg.timeout_connect = 4;
    cfg.timeout_request = 11;
    const hermit::filesystem::FileReader reader{ [&multipart_body](const std::filesystem::path&,
        std::ios_base::openmode mode)
    {
        EXPECT_TRUE((mode & std::ios_base::binary) != 0);
        return multipart_body;
    } };
    const hermit::public_api::HttpExecutor executor{ [&multipart_body](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.host, "comfy-host");
        EXPECT_EQ(request.port, "8188");
        EXPECT_EQ(request.target, "/example-node/submit");
        EXPECT_EQ(request.body, multipart_body);
        EXPECT_EQ(request.content_type, "multipart/form-data; boundary=node-boundary");
        EXPECT_EQ(request.headers.at("X-Node-Token"), "node-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 4 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 11 });
        return hermit::public_api::HttpResponseData{ 201, R"({"accepted":true})", "application/json" };
    } };

    EXPECT_EQ(hermit::cu::ManageApi(cfg, executor, reader), R"({"accepted":true})");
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
        { "GET", hermit::public_api::HttpMethod::kGet, "/api/assets/tags/refine?tags_any=output", "", "", false, false },
        { "POST", hermit::public_api::HttpMethod::kPost, "/api/assets/seed?wait=true", R"({"roots":["output"]})", "application/json", false, false },
        { "GET", hermit::public_api::HttpMethod::kGet, "/api/assets/seed/status", "", "", false, false },
        { "POST", hermit::public_api::HttpMethod::kPost, "/api/assets/seed/cancel", "", "", false, false },
        { "POST", hermit::public_api::HttpMethod::kPost, "/api/assets/prune", "", "", false, false }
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
        cfg.http_headers = R"({"X-Client":"asset-contract"})";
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

TEST(cu, manages_experimental_model_listings_and_webp_previews)
{
    hermit::Config cfg;
    cfg.cu.host = "comfy-host";
    cfg.cu.port = "8188";
    cfg.cu.api_prefix = "api";
    cfg.cu.api_action = "models-experimental";
    const hermit::public_api::HttpExecutor catalog_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/experiment/models");
        return hermit::public_api::HttpResponseData{ 200, R"([{"name":"checkpoints","folders":["checkpoints"],"extensions":[".safetensors"]}])", "application/json" };
    } };
    EXPECT_NO_THROW(hermit::cu::ManageApi(cfg, catalog_executor));

    cfg.cu.api_action = "models-experimental-folder";
    cfg.cu.api_model_folder = "checkpoints";
    const hermit::public_api::HttpExecutor folder_executor{ [](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.target, "/api/experiment/models/checkpoints");
        return hermit::public_api::HttpResponseData{ 200, R"([{"name":"model one.safetensors","pathIndex":0,"modified":1.5,"created":1.0,"size":42}])", "application/json" };
    } };
    EXPECT_NO_THROW(hermit::cu::ManageApi(cfg, folder_executor));

    cfg.cu.api_action = "model-preview";
    cfg.cu.api_model_path_index = "0";
    cfg.cu.api_model_file = "models/preview/experiment one.safetensors";
    const std::string preview{ "RIFF0000WEBP" };
    const hermit::public_api::HttpExecutor preview_executor{ [&preview](const hermit::public_api::HttpRequestData& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/api/experiment/models/preview/checkpoints/0/models/preview/experiment%20one.safetensors");
        return hermit::public_api::HttpResponseData{ 200, preview, "image/webp" };
    } };
    EXPECT_EQ(hermit::cu::ManageApi(cfg, preview_executor), preview);
    EXPECT_TRUE(hermit::cu::ApiReturnsBinary(cfg.cu));

    bool request_sent{};
    const hermit::public_api::HttpExecutor guarded_executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
    {
        request_sent = true;
        return hermit::public_api::HttpResponseData{ 200, "RIFF0000WEBP", "image/webp" };
    } };
    for (const std::string unsafe_path : { "../secret.png", "nested/../secret.png", "/absolute.png", "nested\\secret.png",
        "nested//secret.png", "nested/", "nested/\x01model.png", "nested/\x7fmodel.png" })
    {
        cfg.cu.api_model_file = unsafe_path;
        request_sent = false;
        EXPECT_THROW(hermit::cu::ManageApi(cfg, guarded_executor), std::invalid_argument) << unsafe_path;
        EXPECT_FALSE(request_sent) << unsafe_path;
    }
    for (const std::string& action : { "models-experimental-folder", "model-preview" })
    {
        cfg.cu.api_action = action;
        for (const std::string unsafe_folder : { ".", "..", "nested/folder", "nested\\folder" })
        {
            cfg.cu.api_model_file = "model.png";
            cfg.cu.api_model_folder = unsafe_folder;
            request_sent = false;
            EXPECT_THROW(hermit::cu::ManageApi(cfg, guarded_executor), std::invalid_argument) << action << ": " << unsafe_folder;
            EXPECT_FALSE(request_sent) << action << ": " << unsafe_folder;
        }
    }

    cfg.cu.api_model_folder = "checkpoints";
    cfg.cu.api_model_file = "model.png";
    const hermit::public_api::HttpExecutor invalid_preview_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, "not a webp", "image/png" };
    } };
    EXPECT_THROW(hermit::cu::ManageApi(cfg, invalid_preview_executor), hermit::CommandLineException);
}

TEST(cu, forwards_asset_export_task_status_url_and_archive_routes)
{
    struct RequestCase
    {
        std::string method;
        hermit::public_api::HttpMethod expected_method;
        std::string path;
        std::string body;
        std::string content_type;
        int response_status;
        std::string response_body;
        bool raw_response;
    };
    const std::string task_id{ "4f1f3c6a-0d64-4ee5-86b0-5e558a4bf011" };
    const std::string export_name{ "comfy-export-2026-12-04-abcdef12.zip" };
    const std::string archive_path{ "/api/view?filename=" + export_name + "&type=temp&subfolder=exports" };
    const std::string archive_bytes{ 'P', 'K', '\0', static_cast<char>(0xFF) };
    const std::vector<RequestCase> cases
    {
        { "POST", hermit::public_api::HttpMethod::kPost, "/api/assets/export",
            R"({"asset_ids":["01234567-89ab-cdef-0123-456789abcdef"]})", "application/json", 202,
            "{\"task_id\":\"" + task_id + "\",\"status\":\"created\",\"message\":\"Export task created. Use task_id to track progress.\"}", false },
        { "GET", hermit::public_api::HttpMethod::kGet, "/api/tasks/" + task_id, "", "", 200,
            "{\"id\":\"" + task_id + "\",\"idempotency_key\":\"export:key\",\"task_name\":\"task:export\","
            "\"payload\":{\"job_ids\":[],\"asset_ids\":[\"01234567-89ab-cdef-0123-456789abcdef\"],"
            "\"naming_strategy\":\"group_by_job_time\",\"job_asset_name_filters\":{},\"include_previews\":false},"
            "\"status\":\"running\",\"create_time\":\"2026-12-04T00:00:00Z\","
            "\"update_time\":\"2026-12-04T00:00:01Z\"}", false },
        { "GET", hermit::public_api::HttpMethod::kGet, "/api/assets/exports/" + export_name, "", "", 200,
            R"({"url":"/api/view?filename=comfy-export-2026-12-04-abcdef12.zip&type=temp&subfolder=exports"})", false },
        { "GET", hermit::public_api::HttpMethod::kGet, archive_path, "", "", 200, archive_bytes, true }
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
        cfg.http_headers = R"({"Cookie":"session=asset-export-user"})";
        cfg.cu.api_raw_response = test_case.raw_response;
        const hermit::public_api::HttpExecutor executor{ [&test_case](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, test_case.expected_method);
            EXPECT_EQ(request.target, test_case.path);
            EXPECT_EQ(request.body, test_case.body);
            EXPECT_EQ(request.content_type, test_case.content_type);
            EXPECT_EQ(request.headers.at("Cookie"), "session=asset-export-user");
            return hermit::public_api::HttpResponseData{ test_case.response_status, test_case.response_body,
                test_case.raw_response ? "application/zip" : "application/json" };
        } };

        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), test_case.response_body) << test_case.path;
        EXPECT_EQ(hermit::cu::ApiReturnsBinary(cfg.cu), test_case.raw_response) << test_case.path;
    }
}

TEST(cu, manages_asset_export_with_typed_routes_and_authenticated_headers)
{
    const std::string task_id{ "4f1f3c6a-0d64-4ee5-86b0-5e558a4bf011" };
    const std::string export_name{ "comfy-export-2026-12-04-abcdef12.zip" };
    const std::string task_response{ "{\"id\":\"" + task_id + "\",\"idempotency_key\":\"export:key\",\"task_name\":\"task:export\","
        "\"payload\":{\"job_ids\":[],\"asset_ids\":[\"01234567-89ab-cdef-0123-456789abcdef\"],"
        "\"naming_strategy\":\"preserve\",\"job_asset_name_filters\":{},\"include_previews\":false},"
        "\"status\":\"completed\",\"create_time\":\"2026-12-04T00:00:00Z\","
        "\"update_time\":\"2026-12-04T00:00:01Z\",\"result\":{\"success\":true}}" };
    const std::string archive_bytes{ 'P', 'K', '\0', static_cast<char>(0xFF) };
    struct Case
    {
        std::string action;
        std::string target;
        std::string body;
        int status;
        std::string response;
        bool binary;
    };
    const std::vector<Case> cases
    {
        { "asset-export", "/api/assets/export", R"({"asset_ids":["01234567-89ab-cdef-0123-456789abcdef"],"naming_strategy":"preserve"})",
            202, "{\"task_id\":\"" + task_id + "\",\"status\":\"created\",\"message\":\"Export task created\"}", false },
        { "asset-export-status", "/api/tasks/" + task_id, "", 200, task_response, false },
        { "asset-export-url", "/api/assets/exports/" + export_name, "", 200,
            R"({"url":"/api/view?filename=comfy-export-2026-12-04-abcdef12.zip&type=temp&subfolder=exports"})", false },
        { "asset-export-download", "/api/view?filename=" + export_name + "&type=temp&subfolder=exports", "", 200, archive_bytes, true }
    };

    for (const Case& test_case : cases)
    {
        hermit::Config cfg;
        cfg.cu.host = "comfy-host";
        cfg.cu.port = "8188";
        cfg.cu.api_action = test_case.action;
        cfg.cu.api_prefix = "api";
        cfg.cu.api_task_id = task_id;
        cfg.cu.api_export_name = export_name;
        cfg.cu.api_options = test_case.body;
        cfg.http_headers = R"({"Cookie":"session=asset-export-user"})";
        const hermit::public_api::HttpExecutor executor{ [&test_case](const hermit::public_api::HttpRequestData& request)
        {
            EXPECT_EQ(request.method, test_case.action == "asset-export" ? hermit::public_api::HttpMethod::kPost : hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, test_case.target);
            EXPECT_EQ(request.headers.at("Cookie"), "session=asset-export-user");
            if (!test_case.body.empty()) EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(test_case.body));
            return hermit::public_api::HttpResponseData{ test_case.status, test_case.response, test_case.binary ? "application/zip" : "application/json" };
        } };
        EXPECT_EQ(hermit::cu::ManageApi(cfg, executor), test_case.response) << test_case.action;
        EXPECT_EQ(hermit::cu::ApiReturnsBinary(cfg.cu), test_case.binary) << test_case.action;
    }
}

TEST(cu, rejects_invalid_asset_export_requests_and_responses)
{
    hermit::Config cfg;
    cfg.cu.host = "comfy-host";
    cfg.cu.port = "8188";
    cfg.cu.api_action = "asset-export";
    cfg.cu.api_options = R"({"asset_ids":[]})";
    const hermit::public_api::HttpExecutor unused_executor{ [](const hermit::public_api::HttpRequestData&)
    {
        ADD_FAILURE() << "Invalid Asset Export input must be rejected before sending an HTTP request";
        return hermit::public_api::HttpResponseData{};
    } };
    cfg.cu.api_action = "asset-export-status";
    cfg.cu.api_options.clear();
    EXPECT_THROW(hermit::cu::ManageApi(cfg, unused_executor), std::invalid_argument);
    cfg.cu.api_task_id = "not-a-uuid";
    EXPECT_THROW(hermit::cu::ManageApi(cfg, unused_executor), std::invalid_argument);

    cfg.cu.api_action = "asset-export";
    cfg.cu.api_task_id.clear();
    cfg.cu.api_options = R"({"asset_ids":[]})";
    EXPECT_THROW(hermit::cu::ManageApi(cfg, unused_executor), std::invalid_argument);

    cfg.cu.api_options = R"({"asset_ids":["not-a-uuid"]})";
    EXPECT_THROW(hermit::cu::ManageApi(cfg, unused_executor), std::invalid_argument);

    cfg.cu.api_options = R"({"asset_ids":["01234567-89ab-cdef-0123-456789abcdef"]})";
    const hermit::public_api::HttpExecutor invalid_response{ [](const hermit::public_api::HttpRequestData&)
    {
        return hermit::public_api::HttpResponseData{ 200, R"({"task_id":"bad","status":"created","message":"ok"})", "application/json" };
    } };
    EXPECT_THROW(hermit::cu::ManageApi(cfg, invalid_response), hermit::CommandLineException);

    cfg.cu.api_options.clear();
    const std::vector<std::string> invalid_export_names{
        "", ".zip", "export.ZIP", "export name.zip", "../outside.zip", "folder/export.zip", "export%2Fname.zip" };
    for (const std::string& action : { "asset-export-url", "asset-export-download" })
    {
        cfg.cu.api_action = action;
        for (const std::string& export_name : invalid_export_names)
        {
            cfg.cu.api_export_name = export_name;
            EXPECT_THROW(hermit::cu::ManageApi(cfg, unused_executor), std::invalid_argument)
                << action << ": " << export_name;
        }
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
        cfg.http_headers = R"({"Authorization":"Bearer deploy-token"})";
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
        cfg.http_headers = R"({"Authorization":"Bearer agent-token"})";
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

    bool request_sent{};
    const hermit::public_api::HttpExecutor executor{ [&request_sent](const hermit::public_api::HttpRequestData&)
    {
        request_sent = true;
        return hermit::public_api::HttpResponseData{ 200, "{}" };
    } };
    for (const std::string& unsafe_path : { "/absolute/file", "\\root/file", "nested\\file", "nested//file",
        "nested/./file", "nested/../file", "X:/file", "nested%2Ffile", "nested\nfile", "nested\x7f" })
    {
        hermit::Config unsafe_cfg;
        unsafe_cfg.cu.api_action = "userdata-get";
        unsafe_cfg.cu.userdata_path = unsafe_path;
        request_sent = false;
        EXPECT_THROW(hermit::cu::ManageApi(unsafe_cfg, executor), hermit::CommandLineException) << unsafe_path;
        EXPECT_FALSE(request_sent) << unsafe_path;
    }
    for (const std::string& unsafe_destination : { "/absolute/file", "nested\\file", "nested//file",
        "nested/./file", "nested/../file", "X:/file", "nested%2Ffile", "nested\rfile", "nested\x7f" })
    {
        hermit::Config unsafe_cfg;
        unsafe_cfg.cu.api_action = "userdata-move";
        unsafe_cfg.cu.userdata_path = "source/file";
        unsafe_cfg.cu.userdata_destination = unsafe_destination;
        request_sent = false;
        EXPECT_THROW(hermit::cu::ManageApi(unsafe_cfg, executor), hermit::CommandLineException) << unsafe_destination;
        EXPECT_FALSE(request_sent) << unsafe_destination;
    }
    for (const std::string& unsafe_node : { ".", "..", "node/../other", "node\\other", "node\nother" })
    {
        hermit::Config unsafe_cfg;
        unsafe_cfg.cu.api_action = "object-info";
        unsafe_cfg.cu.api_node_class = unsafe_node;
        request_sent = false;
        EXPECT_THROW(hermit::cu::ManageApi(unsafe_cfg, executor), std::invalid_argument) << unsafe_node;
        EXPECT_FALSE(request_sent) << unsafe_node;
    }
    for (const std::string& unsafe_folder : { ".", "..", "folder/../other", "folder\\other", "folder\nother" })
    {
        hermit::Config unsafe_cfg;
        unsafe_cfg.cu.api_action = "models-folder";
        unsafe_cfg.cu.api_model_folder = unsafe_folder;
        request_sent = false;
        EXPECT_THROW(hermit::cu::ManageApi(unsafe_cfg, executor), std::invalid_argument) << unsafe_folder;
        EXPECT_FALSE(request_sent) << unsafe_folder;
    }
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
    cfg.cu.client_id = "client&one/part";
    EXPECT_EQ(hermit::cu::MakeWebsocketTarget(cfg.cu), "/api/ws?clientId=client%26one/part");
    cfg.cu.client_id = "client one";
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
    const nlohmann::json binary_event = nlohmann::json::parse(output[1]);
    EXPECT_EQ(binary_event.at("type"), "binary");
    EXPECT_EQ(binary_event.at("data"), "YWJj");

    cfg.http_headers = R"({"Sec-WebSocket-Key":"override"})";
    bool executor_called{};
    const hermit::public_api::WebsocketSessionExecutor unused_executor{ [&executor_called](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketMessageSource&, const hermit::public_api::WebsocketMessageHandler&)
    {
        executor_called = true;
    } };
    EXPECT_THROW(hermit::cu::ReceiveEvents(cfg, unused_executor, writer), std::invalid_argument);
    EXPECT_FALSE(executor_called);
}

TEST(cu, routes_event_receive_through_shared_session_executor)
{
    hermit::Config cfg;
    cfg.cu.host = "https://comfy.example.test";
    cfg.cu.port = "9443";
    cfg.cu.event_count = 2;
    cfg.http_headers = R"({"X-Proxy-Token":"events"})";
    cfg.timeout_connect = 5;
    cfg.timeout_request = 10;
    std::vector<std::string> output;
    const hermit::public_api::WebsocketSessionExecutor executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketMessageSource& source,
        const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "comfy.example.test");
        EXPECT_EQ(request.port, "9443");
        EXPECT_EQ(request.target, "/ws");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 5 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 10 });
        EXPECT_EQ(request.headers.at("X-Proxy-Token"), "events");
        std::string outgoing_message;
        EXPECT_EQ(source(outgoing_message), hermit::public_api::WebsocketMessageSourceResult::kWait);
        EXPECT_TRUE(outgoing_message.empty());
        EXPECT_TRUE(handler({ R"({"type":"progress"})", false }));
        EXPECT_FALSE(handler({ "abc", true }));
    } };
    const hermit::cu::WebsocketEventWriter writer{ [&output](std::string_view message)
    {
        output.emplace_back(message);
    } };

    hermit::cu::ReceiveEvents(cfg, executor, writer);

    ASSERT_EQ(output.size(), 2U);
    EXPECT_EQ(output[0], R"({"type":"progress"})");
    const nlohmann::json binary_event = nlohmann::json::parse(output[1]);
    EXPECT_EQ(binary_event.at("type"), "binary");
    EXPECT_EQ(binary_event.at("data"), "YWJj");
}

TEST(cu, websocket_output_failure_stops_event_processing)
{
    hermit::Config cfg;
    int writes{};
    int delivered{};
    const hermit::public_api::WebsocketSessionExecutor executor{ [&delivered](
        const hermit::public_api::HttpRequestData&, const hermit::public_api::WebsocketMessageSource&,
        const hermit::public_api::WebsocketMessageHandler& handler)
    {
        ++delivered;
        handler({ "first", true });
        ++delivered;
        handler({ "second", false });
    } };
    const hermit::cu::WebsocketEventWriter writer{ [&writes](std::string_view)
    {
        ++writes;
        throw std::runtime_error{ "injected output failure" };
    } };
    EXPECT_THROW(hermit::cu::ReceiveEvents(cfg, executor, writer), std::runtime_error);
    EXPECT_EQ(writes, 1);
    EXPECT_EQ(delivered, 1);
}

TEST(cu, strips_http_scheme_without_enabling_secure_transport_for_events)
{
    hermit::Config cfg;
    cfg.cu.host = "http://comfy.example.test";
    cfg.cu.port = "8188";
    cfg.cu.event_count = 1;
    std::vector<std::string> output;
    const hermit::public_api::WebsocketSessionExecutor executor{ [](const hermit::public_api::HttpRequestData& request,
        const hermit::public_api::WebsocketMessageSource&, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "comfy.example.test");
        EXPECT_EQ(request.port, "8188");
        EXPECT_EQ(request.target, "/ws");
        EXPECT_FALSE(request.secure_transport);
        EXPECT_FALSE(handler({ "event", false }));
    } };
    const hermit::cu::WebsocketEventWriter writer{ [&output](std::string_view message) { output.emplace_back(message); } };

    hermit::cu::ReceiveEvents(cfg, executor, writer);

    EXPECT_EQ(output, (std::vector<std::string>{ "event" }));
}

TEST(cu, leaves_comfyui_event_streams_unlimited_when_event_count_is_zero)
{
    hermit::Config cfg;
    std::vector<std::string> output;
    const hermit::cu::WebsocketEventWriter writer{ [&output](std::string_view message) { output.emplace_back(message); } };
    const hermit::cu::WebsocketExecutor websocket_executor{ [](std::string_view, std::string_view, std::string_view,
        const hermit::cu::WebsocketEventHandler& handler)
    {
        EXPECT_TRUE(handler("one", false));
        EXPECT_TRUE(handler("two", false));
        EXPECT_TRUE(handler("three", true));
    } };
    hermit::cu::ReceiveEvents(cfg, websocket_executor, writer);
    ASSERT_EQ(output.size(), 3U);

    output.clear();
    const hermit::public_api::WebsocketSessionExecutor session_executor{ [](const hermit::public_api::HttpRequestData&,
        const hermit::public_api::WebsocketMessageSource&, const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_TRUE(handler({ "one", false }));
        EXPECT_TRUE(handler({ "two", true }));
        EXPECT_TRUE(handler({ "three", false }));
    } };
    hermit::cu::ReceiveEvents(cfg, session_executor, writer);
    EXPECT_EQ(output.size(), 3U);
}

TEST(cu, sends_and_receives_generic_websocket_frames)
{
    hermit::Config cfg;
    cfg.cu.host = "https://comfy-host";
    cfg.cu.port = "8188";
    cfg.cu.api_path = "/api/agent/events?cursor=latest";
    cfg.cu.api_websocket_token = "a&b";
    cfg.cu.api_user_id = "user_1";
    cfg.http_headers = R"({"Authorization":"Bearer token"})";
    cfg.cu.api_websocket_messages = { R"({"type":"message","text":"hello"})" };
    cfg.cu.api_websocket_binary_files = { "preview.bin" };
    cfg.cu.api_websocket_receive_count = 2;
    cfg.timeout_connect = 5;
    cfg.timeout_request = 10;
    std::vector<std::string> output;
    const hermit::public_api::WebsocketExecutor executor{ [](const hermit::public_api::HttpRequestData& request,
        const std::vector<hermit::public_api::WebsocketMessage>& outgoing_messages, std::size_t receive_count,
        const hermit::public_api::WebsocketMessageHandler& handler)
    {
        EXPECT_EQ(request.host, "comfy-host");
        EXPECT_EQ(request.port, "8188");
        EXPECT_TRUE(request.secure_transport);
        EXPECT_EQ(request.target, "/api/agent/events?cursor=latest&token=a%26b");
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 5 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 10 });
        EXPECT_EQ(request.headers.at("comfy-user"), "user_1");
        EXPECT_EQ(request.headers.at("Authorization"), "Bearer token");
        ASSERT_EQ(outgoing_messages.size(), 2U);
        EXPECT_EQ(nlohmann::json::parse(outgoing_messages[0].data).at("text"), "hello");
        EXPECT_FALSE(outgoing_messages[0].binary);
        EXPECT_EQ(outgoing_messages[1].data, (std::string{ "\x00\xFF", 2 }));
        EXPECT_TRUE(outgoing_messages[1].binary);
        EXPECT_EQ(receive_count, 2U);
        EXPECT_TRUE(handler({ R"({"type":"ack"})", false }));
        EXPECT_TRUE(handler({ "abc", true }));
    } };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
    {
        return std::string{ "\x00\xFF", 2 };
    } };
    const hermit::public_api::WebsocketMessageHandler writer{ [&output](const hermit::public_api::WebsocketMessage& message)
    {
        output.emplace_back(message.binary ? "binary" : message.data);
        return true;
    } };

    hermit::cu::PerformApiWebsocket(cfg, executor, reader, writer);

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
        const std::vector<hermit::public_api::WebsocketMessage>&, std::size_t, const hermit::public_api::WebsocketMessageHandler&) {} };
    const hermit::public_api::WebsocketMessageHandler handler{ [](const hermit::public_api::WebsocketMessage&) { return true; } };
    const hermit::filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode) { return std::string{}; } };

    for (const auto path : { "/api/%2e%2e/agent", "/api/%5cagent", "/%2fremote", "/api/%00agent", "/api/%zz",
        "/api/../agent", "/api/%7fagent", "/api/agent?x=%zz" })
    {
        cfg.cu.api_path = path;
        EXPECT_THROW(hermit::cu::PerformApiWebsocket(cfg, executor, reader, handler), std::invalid_argument) << path;
    }
    cfg.cu.api_path = "/api/agent";
    cfg.http_headers = R"({"Sec-WebSocket-Key":"override"})";
    EXPECT_THROW(hermit::cu::PerformApiWebsocket(cfg, executor, reader, handler), std::invalid_argument);
    for (const auto headers : { R"({"X-Test":"a","x-test":"b"})", R"({"X-Test":"a","X-\u0054est":"b"})",
        R"({"Comfy-User":"override"})" })
    {
        cfg.http_headers = headers;
        EXPECT_THROW(hermit::cu::PerformApiWebsocket(cfg, executor, reader, handler), std::invalid_argument);
    }
    cfg.http_headers.clear();
    cfg.cu.api_websocket_messages = { "[]" };
    EXPECT_THROW(hermit::cu::PerformApiWebsocket(cfg, executor, reader, handler), std::invalid_argument);
    cfg.cu.api_websocket_messages = { R"({"type":"first","type":"second"})" };
    EXPECT_THROW(hermit::cu::PerformApiWebsocket(cfg, executor, reader, handler), std::invalid_argument);
}

TEST(cu, rejects_unsafe_generic_http_paths_before_reading_or_sending)
{
    hermit::Config cfg;
    cfg.cu.api_action = "request";
    cfg.cu.api_method = "POST";
    cfg.cu.api_body_file = "unused";
    bool read{};
    bool sent{};
    const hermit::filesystem::FileReader reader{ [&read](const std::filesystem::path&, std::ios_base::openmode)
    { read = true; return std::string{}; } };
    const hermit::public_api::HttpExecutor executor{ [&sent](const hermit::public_api::HttpRequestData&)
    { sent = true; return hermit::public_api::HttpResponseData{ 200, "{}" }; } };
    for (const auto path : { "/api/%2e%2e/agent", "/api/%5cagent", "/%2fremote", "/api/%00agent", "/api/%zz",
        "/api/../agent", "/api/%7fagent", "/api/agent?x=%zz" })
    {
        cfg.cu.api_path = path;
        EXPECT_THROW(hermit::cu::ManageApi(cfg, executor, reader), std::invalid_argument) << path;
        EXPECT_FALSE(read) << path;
        EXPECT_FALSE(sent) << path;
    }
}
