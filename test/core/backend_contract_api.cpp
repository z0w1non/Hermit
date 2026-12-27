#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "config.hpp"
#include "errors.hpp"
#include "public_http_adapter.hpp"
#include "public_http_api.hpp"
#include "http_headers_internal.hpp"
#include "http.hpp"
#include "http_target_internal.hpp"
#include "cu_manage_validation_internal.hpp"
#include "transport_timeout_internal.hpp"
#include "websocket_message_limit_internal.hpp"
#include "llm_video_contract_internal.hpp"
#include "backend_operation_contract.hpp"
#include "chat_media_contract_internal.hpp"
#include "backend_failure_internal.hpp"
#include "llm_api.hpp"
#include "text_backend_catalog.hpp"
#include "token_usage_internal.hpp"
#include "stream_buffer_internal.hpp"
#include "string_utils.hpp"
#include "llm_http_api_internal.hpp"
#include "path_segment_internal.hpp"
#include "json_object_keys_internal.hpp"
#include "generation_json_internal.hpp"
#include "sd_runtime_api.hpp"
#include "sb_runtime_api.hpp"

TEST(backend_contract, absolute_http_url_schemes)
{
    for (const auto* url : { "http://example.test", "HTTP://example.test/path", "hTtPs://example.test:443/" })
    {
        SCOPED_TRACE(url);
        EXPECT_TRUE(hermit::IsAbsoluteHttpUrl(url));
    }
    for (const auto* url : { "", "/path", "http:///path", "ftp://example.test", "https://example.test/%GG" })
    {
        SCOPED_TRACE(url);
        EXPECT_FALSE(hermit::IsAbsoluteHttpUrl(url));
    }
}

TEST(backend_contract, rejects_nested_path_traversal_and_preserves_query_values)
{
    std::string traversal{ "%2e%2e" };
    for (int depth{}; depth < 12; ++depth)
    {
        SCOPED_TRACE(depth);
        EXPECT_FALSE(hermit::internal::IsSafeLocalHttpTarget("/models/" + traversal));
        std::string next;
        for (char character : traversal)
        {
            if (character == '%') next += "%25";
            else next += character;
        }
        traversal = std::move(next);
    }
    EXPECT_TRUE(hermit::internal::IsSafeLocalHttpTarget("/models?cursor=..%2Fother"));
    EXPECT_FALSE(hermit::internal::IsSafeLocalHttpTarget("/models/%00"));
    EXPECT_FALSE(hermit::internal::IsSafeLocalHttpTarget("/models/%"));
}

TEST(backend_contract, local_http_targets_share_validation_across_adapters)
{
    hermit::Config cfg;
    cfg.llm.api_method = "GET";
    const hermit::filesystem::FileReader reader{ [](const auto&, auto) { return std::string{}; } };
    for (const auto* target : { "/", "/models/a%2Fb?cursor=x%20y", "/path?next=..%2Fother" })
    {
        SCOPED_TRACE(target);
        EXPECT_TRUE(hermit::internal::IsSafeLocalHttpTarget(target));
        EXPECT_TRUE(hermit::cu::detail::IsSafeApiPath(target));
        cfg.llm.api_path = target;
        EXPECT_NO_THROW(hermit::llm::internal::BuildApiRequestData(cfg, reader));
    }
    for (const auto* target : { "", "//host/path", "/a/../b", "/a/%2e%2e/b", "/a/%252e%252e/b", "/a/%25252e%25252e/b", "/a/%25oops/%252e%252e/b", "/a%2F..%2Fb", "/a%5Cb",
             "/a%00b", "/a%7Fb", "/a%", "/a?x=%GG", "/a#fragment", "/a b", "/a\\b" })
    {
        SCOPED_TRACE(target);
        EXPECT_FALSE(hermit::internal::IsSafeLocalHttpTarget(target));
        EXPECT_FALSE(hermit::cu::detail::IsSafeApiPath(target));
        cfg.llm.api_path = target;
        EXPECT_THROW(hermit::llm::internal::BuildApiRequestData(cfg, reader), std::invalid_argument);
    }
}

TEST(backend_contract, http_headers_are_validated_before_transport)
{
    using namespace hermit::public_api;
    HttpTransportOptions options;
    options.authorization = "Bearer example";
    auto request{ MakeHttpRequestData("https://example.test", "443", "/", {}, options) };
    EXPECT_NO_THROW(internal::ValidateHttpHeaders(request));
    options.authorization = "Bearer example\r\nInjected: yes";
    EXPECT_THROW(MakeHttpRequestData("example.test", "443", "/", {}, options), std::invalid_argument);

    bool called{};
    const auto executor{ MakeHttpExecutor({}, [&called](const HttpRequestData&)
    {
        called = true;
        return HttpResponseData{};
    }) };
    request.headers.emplace("aUtHoRiZaTiOn", "Bearer other");
    EXPECT_THROW(executor(request), std::invalid_argument);
    EXPECT_FALSE(called);
    request.options.authorization.reset();
    request.headers.emplace("Authorization", "Bearer other");
    EXPECT_THROW(executor(request), std::invalid_argument);
    request.headers.clear();
    request.headers.emplace("X-Test", "value\nInjected: yes");
    EXPECT_THROW(executor(request), std::invalid_argument);
    request.headers.clear();
    request.headers.emplace("Bad Name", "value");
    EXPECT_THROW(executor(request), std::invalid_argument);
    request.headers.clear();
    request.headers.emplace("X-Trace", "one");
    request.headers.emplace("x-trace", "two");
    EXPECT_THROW(executor(request), std::invalid_argument);
    EXPECT_FALSE(called);
    request.headers.clear();
    request.content_type = "application/json\r\nInjected: yes";
    EXPECT_THROW(executor(request), std::invalid_argument);
    EXPECT_FALSE(called);
    request.content_type = "application/json";
    EXPECT_NO_THROW(executor(request));
    EXPECT_TRUE(called);
}

TEST(backend_contract, authentication_presence_includes_standard_key_headers)
{
    using namespace hermit::public_api;
    HttpRequestData request;
    EXPECT_FALSE(internal::HasAuthenticationHeader(request));
    request.headers.emplace("X-Trace", "fixture");
    EXPECT_FALSE(internal::HasAuthenticationHeader(request));
    for (const std::string name : { "aUtHoRiZaTiOn", "X-API-Key", "Api-Key" })
    {
        request.headers.emplace(name, "fixture-secret");
        EXPECT_TRUE(internal::HasAuthenticationHeader(request));
        request.headers.erase(name);
    }
    request.options.authorization = "Bearer fixture-secret";
    EXPECT_TRUE(internal::HasAuthenticationHeader(request));
}

TEST(backend_contract, tcp_rejects_invalid_header_values_before_writing)
{
    hermit::Tcp transport;
    auto request{ hermit::Tcp::MakePostJsonRequest("example.test", "/", "{}") };
    request.set(boost::beast::http::field::authorization, "Bearer fixture\r\nInjected: yes");
    EXPECT_THROW(transport.PerformRequest(request), std::invalid_argument);
    EXPECT_THROW(transport.StreamRequest(request, [](std::string_view) { return true; }), std::invalid_argument);
}

TEST(backend_contract, winhttp_timeout_conversion_preserves_signed_range)
{
    using hermit::public_api::internal::WinHttpTimeoutMilliseconds;
    using namespace std::chrono;
    constexpr auto maximum{ std::numeric_limits<int>::max() };
    EXPECT_EQ(WinHttpTimeoutMilliseconds(milliseconds{ -1 }), 0);
    EXPECT_EQ(WinHttpTimeoutMilliseconds(milliseconds{ 0 }), 0);
    EXPECT_EQ(WinHttpTimeoutMilliseconds(milliseconds{ 1 }), 1);
    EXPECT_EQ(WinHttpTimeoutMilliseconds(milliseconds{ maximum }), maximum);
    EXPECT_EQ(WinHttpTimeoutMilliseconds(milliseconds{ static_cast<std::int64_t>(maximum) + 1 }), maximum);
    EXPECT_EQ(WinHttpTimeoutMilliseconds(milliseconds::max()), maximum);
}

TEST(backend_contract, winhttp_buffer_lengths_reject_narrowing)
{
    using namespace hermit::public_api::internal;
    constexpr auto conversion_max{ static_cast<std::size_t>(std::numeric_limits<int>::max()) };
    constexpr auto buffer_max{ static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max()) };
    EXPECT_EQ(WindowsConversionLength(0), 0);
    EXPECT_EQ(WindowsConversionLength(conversion_max), std::numeric_limits<int>::max());
    EXPECT_THROW(WindowsConversionLength(conversion_max + 1), std::length_error);
    EXPECT_EQ(WinHttpBufferLength(buffer_max), std::numeric_limits<std::uint32_t>::max());
    if constexpr (sizeof(std::size_t) > sizeof(std::uint32_t))
        EXPECT_THROW(WinHttpBufferLength(buffer_max + 1), std::length_error);
}

TEST(backend_contract, windows_network_port_rejects_truncation_and_partial_values)
{
    using hermit::public_api::internal::WindowsNetworkPort;
    EXPECT_EQ(WindowsNetworkPort("1"), 1);
    EXPECT_EQ(WindowsNetworkPort("65535"), 65535);
    for (const std::string_view invalid : { "", "0", "65536", "999999999999999999999", "80x", "-1", "+80", " 80" })
        EXPECT_THROW(WindowsNetworkPort(invalid), std::invalid_argument);
}

TEST(backend_contract, websocket_message_limit_checks_before_append_without_overflow)
{
    using hermit::public_api::internal::CheckWebsocketMessageSize;
    constexpr auto maximum{ std::numeric_limits<std::size_t>::max() };
    EXPECT_NO_THROW(CheckWebsocketMessageSize(4, 6, 10));
    EXPECT_NO_THROW(CheckWebsocketMessageSize(10, 0, 10));
    EXPECT_THROW(CheckWebsocketMessageSize(10, 1, 10), std::runtime_error);
    EXPECT_THROW(CheckWebsocketMessageSize(11, 0, 10), std::runtime_error);
    EXPECT_THROW(CheckWebsocketMessageSize(maximum, 1, maximum), std::runtime_error);
}

TEST(backend_contract, video_media_decoder_checks_format_and_preserves_bytes)
{
    using hermit::llm::internal::DecodeVideoMedia;
    const std::string mp4{ "\0\0\0\x10" "ftypisom", 12 };
    const std::string zip{ "PK\x03\x04" "payload", 11 };
    const auto encode = [](const std::string& bytes)
    {
        return nlohmann::json(hermit::string_utils::Base64Encode(bytes));
    };
    EXPECT_EQ(DecodeVideoMedia(encode(mp4), "depth", "video", false), mp4);
    EXPECT_EQ(DecodeVideoMedia(encode(zip), "bodies", "vertices", true), zip);
    EXPECT_THROW(DecodeVideoMedia(encode(zip), "depth", "video", false), hermit::CommandLineException);
    EXPECT_THROW(DecodeVideoMedia(encode(mp4), "depth", "depth", true), hermit::CommandLineException);
    EXPECT_THROW(DecodeVideoMedia(nlohmann::json("%%% !"), "depth", "video", false), hermit::CommandLineException);
    EXPECT_THROW(DecodeVideoMedia(nlohmann::json(""), "depth", "video", false), hermit::CommandLineException);
    EXPECT_THROW(DecodeVideoMedia(nlohmann::json(nullptr), "depth", "video", false), hermit::CommandLineException);
    try
    {
        DecodeVideoMedia(encode(zip), "depth", "video", false);
        FAIL() << "Invalid media was accepted";
    }
    catch (const boost::exception& error)
    {
        const auto* origin{ boost::get_error_info<hermit::error_info::Origin>(error) };
        ASSERT_NE(origin, nullptr);
        EXPECT_EQ(*origin, hermit::FailureOrigin::kBackendResponse);
    }
}

TEST(backend_contract, event_stream_media_type_is_exact_and_case_insensitive)
{
    using hermit::llm::internal::IsEventStreamContentType;
    for (const std::string_view value : { "text/event-stream", "Text/Event-Stream; charset=utf-8",
        " \tTEXT/EVENT-STREAM \t; charset=UTF-8" })
        EXPECT_TRUE(IsEventStreamContentType(value)) << value;
    for (const std::string_view value : { "", "application/json", "application/text/event-stream",
        "text/event-stream-extra", "text/event-streaming", "text/plain; note=text/event-stream" })
        EXPECT_FALSE(IsEventStreamContentType(value)) << value;
}

TEST(backend_contract, json_media_type_requires_a_valid_complete_subtype)
{
    using hermit::llm::internal::IsJsonResponseContentType;
    for (const std::string_view value : { "application/json", " \tApplication/JSON \t; charset=UTF-8", "application/problem+JSON" })
        EXPECT_TRUE(IsJsonResponseContentType(value)) << value;
    for (const std::string_view value : { "", "+json", "/+json", "application/+json", "application/json-extra",
        "text/plain; note=application/json", "application/json/extra", "application/a b+json" })
        EXPECT_FALSE(IsJsonResponseContentType(value)) << value;
}

namespace
{
    nlohmann::json LoadBackendContracts()
    {
        const auto path{ std::filesystem::path{ __FILE__ }.parent_path() / "fixtures" / "backend-contracts.json" };
        std::ifstream input{ path };
        return nlohmann::json::parse(input);
    }
}

TEST(backend_contract, unique_json_keys_are_scoped_to_each_object)
{
    using hermit::internal::ParseJsonWithUniqueKeys;
    EXPECT_EQ(ParseJsonWithUniqueKeys(R"({"a":{"x":1},"b":[{"x":2},{"x":3}]})")
        .at("b").at(1).at("x"), 3);
    EXPECT_THROW(ParseJsonWithUniqueKeys(R"({"a":1,"\u0061":2})"), std::invalid_argument);
    EXPECT_THROW(ParseJsonWithUniqueKeys(R"({"a":[{"x":1,"x":2}]})"), std::invalid_argument);
    EXPECT_THROW(ParseJsonWithUniqueKeys(std::string(130, '[') + "0" + std::string(130, ']')), std::invalid_argument);
    const std::string framed{ R"(prefix{"a":1}suffix)" };
    const std::string_view slice{ framed.data() + 6, 7 };
    EXPECT_EQ(ParseJsonWithUniqueKeys(slice).at("a"), 1);
    EXPECT_EQ(hermit::internal::ParseOrderedJsonWithUniqueKeys(slice).at("a"), 1);
    EXPECT_THROW(ParseJsonWithUniqueKeys(std::string_view{}), nlohmann::json::parse_error);
}

TEST(backend_contract, openai_compatible_responses_reject_duplicate_keys_without_retry)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_options = R"({"model":"fixture","input":"hello"})";
    int calls{};
    const hermit::public_api::HttpExecutor response{ [&calls](const auto&)
    {
        ++calls;
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"a","id":"b","output":[]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CreateOpenAiResponse(cfg, response), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor count{ [&calls](const auto&)
    {
        ++calls;
        return hermit::public_api::HttpResponseData{ 200,
            R"({"object":"response.input_tokens","input_tokens":1,"input_tokens":2})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::CountOpenAiResponseInputTokens(cfg, count), hermit::CommandLineException);
    EXPECT_EQ(calls, 2);
}

TEST(backend_contract, native_chat_rejects_duplicate_response_keys_without_retry)
{
    hermit::Config cfg;
    int calls{};
    const hermit::public_api::HttpExecutor executor{ [&calls](const auto&)
    {
        ++calls;
        return hermit::public_api::HttpResponseData{ 200, R"({"id":"a","id":"b","done":true})", "application/json" };
    } };
    cfg.llm.api_options = R"({"model":"fixture","messages":[{"role":"user","content":"hello"}]})";
    EXPECT_THROW(hermit::llm::CreateOllamaChat(cfg, executor), hermit::CommandLineException);
    cfg.llm.api_options = R"({"model":"fixture","input":"hello"})";
    EXPECT_THROW(hermit::llm::CreateLmstudioChat(cfg, executor), hermit::CommandLineException);
    EXPECT_EQ(calls, 2);
}

TEST(backend_contract, stream_json_rejects_duplicate_fields_and_excessive_nesting)
{
    using hermit::llm::internal::ParseStreamJson;
    EXPECT_EQ(ParseStreamJson(R"({"a":1,"nested":{"a":2}})").at("nested").at("a"), 2);
    EXPECT_THROW(ParseStreamJson(R"({"type":"start","ty\u0070e":"end"})"), hermit::CommandLineException);
    EXPECT_THROW(ParseStreamJson(std::string(130, '[') + "0" + std::string(130, ']')), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::internal::ParseResponseJson("invalid-json"), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::internal::ParseResponseJson(R"({"value":1,"value":2})"), hermit::CommandLineException);
}

TEST(backend_contract, identifies_malformed_backend_responses)
{
    for (const bool stream : { false, true })
    {
        try
        {
            if (stream) hermit::llm::internal::ParseStreamJson("invalid-json");
            else hermit::llm::internal::ParseResponseJson("invalid-json");
            FAIL() << "Invalid response was accepted";
        }
        catch (const boost::exception& error)
        {
            const auto* origin{ boost::get_error_info<hermit::error_info::Origin>(error) };
            ASSERT_NE(origin, nullptr);
            EXPECT_EQ(*origin, hermit::FailureOrigin::kBackendResponse);
        }
    }
}

TEST(backend_contract, identifies_health_response_errors_separately_from_input)
{
    hermit::Config cfg;
    const hermit::public_api::HttpExecutor invalid_response{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, "invalid", "text/plain" };
    } };
    for (const bool ollama : { false, true })
    {
        try
        {
            if (ollama) hermit::llm::CheckOllamaHealth(cfg, invalid_response);
            else hermit::llm::CheckLlamaCppHealth(cfg, invalid_response);
            FAIL() << "Invalid health response was accepted";
        }
        catch (const boost::exception& error)
        {
            const auto* origin{ boost::get_error_info<hermit::error_info::Origin>(error) };
            ASSERT_NE(origin, nullptr);
            EXPECT_EQ(*origin, hermit::FailureOrigin::kBackendResponse);
        }
    }
    cfg.llm.model_action = "invalid";
    try
    {
        hermit::llm::CheckVllmHealth(cfg, invalid_response);
        FAIL() << "Invalid action was accepted";
    }
    catch (const boost::exception& error)
    {
        const auto* origin{ boost::get_error_info<hermit::error_info::Origin>(error) };
        EXPECT_EQ(origin, nullptr);
    }
}

TEST(backend_contract, dedicated_json_options_reject_duplicate_keys_before_transport)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.model = "fixture";
    cfg.llm.prompt = "hello";
    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.llm.embedding_options = R"({"truncate":true,"\u0074runcate":false})";
    EXPECT_THROW(hermit::llm::internal::BuildEmbeddingRequest(cfg), hermit::CommandLineException);
    cfg.llm.tokenize_options = R"({"return_token_strs":true,"\u0072eturn_token_strs":false})";
    const hermit::public_api::HttpExecutor executor{ [](const auto&) -> hermit::public_api::HttpResponseData
    {
        ADD_FAILURE() << "Duplicate keys reached transport";
        return {};
    } };
    EXPECT_THROW(hermit::llm::Tokenize(cfg, executor), hermit::CommandLineException);
}

TEST(backend_contract, model_action_options_reject_duplicate_keys_before_transport)
{
    hermit::Config cfg;
    cfg.llm.model_action_options = R"({"model":"first","model":"second"})";
    const hermit::public_api::HttpExecutor executor{ [](const auto&) -> hermit::public_api::HttpResponseData
    {
        ADD_FAILURE() << "Duplicate model action keys reached transport";
        return {};
    } };
    cfg.llm.model_action = "load";
    EXPECT_THROW(hermit::llm::ManageLmstudioModel(cfg, executor), hermit::CommandLineException);
    cfg.llm.model_action = "create";
    EXPECT_THROW(hermit::llm::ManageOllamaModel(cfg, executor), hermit::CommandLineException);
    cfg.llm.model_action = "download";
    EXPECT_THROW(hermit::llm::DownloadLlamaCppModel(cfg, executor), hermit::CommandLineException);
    cfg.llm.backend_name = "ollama";
    cfg.llm.model = "fixture";
    cfg.ollama.model_info_options = R"({"verbose":false,"verbose":true})";
    EXPECT_THROW(hermit::llm::ShowModel(cfg, executor), hermit::CommandLineException);
}

TEST(backend_contract, generation_options_reject_duplicate_keys_before_transport)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"prompt":"first","\u0070rompt":"second"})";
    const hermit::public_api::HttpExecutor executor{ [](const auto&) -> hermit::public_api::HttpResponseData
    {
        ADD_FAILURE() << "Duplicate generation keys reached transport";
        return {};
    } };
    EXPECT_THROW(hermit::llm::CreateLlamaCppCompletion(cfg, executor, {}, {}), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CreateLlamaCppInfill(cfg, executor, {}, {}), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::ControlLlamaCppChatCompletion(cfg, executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::LookupLlamaCppStreams(cfg, executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::ManageKcGeneration(cfg, executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CreateAnthropicMessages(cfg, executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CountAnthropicMessageTokens(cfg, executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CreateLmstudioDecision(cfg, executor), hermit::CommandLineException);
    cfg.llm.backend_name = "vllm";
    EXPECT_THROW(hermit::llm::CreateVllmDecision(cfg, executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CreateVllmOmniImageGeneration(cfg, executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CreateOpenAiResponse(cfg, executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CreateLmstudioChat(cfg, executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CreateOllamaChat(cfg, executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CreateTgModerations(cfg, executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CreateVllmBatchChat(cfg, executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CreateVllmCohereChat(cfg, executor), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::PrepareKcMusic(cfg, executor), hermit::CommandLineException);
    cfg.kc.json_to_grammar_options = R"({"schema":{},"schema":{}})";
    EXPECT_THROW(hermit::llm::ConvertKcJsonToGrammar(cfg, executor), std::invalid_argument);
    cfg.llm.model_action = "start-profile";
    cfg.vllm.profile_options = R"({"x":1,"x":2})";
    EXPECT_THROW(hermit::llm::ExecuteVllmServerAction(cfg, executor), std::invalid_argument);
}

TEST(backend_contract, backend_api_rejects_ambiguous_json_before_transport)
{
    hermit::Config cfg;
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/fixture";
    cfg.llm.api_options = R"({"nested":{"key":1,"\u006bey":2}})";
    const hermit::public_api::HttpExecutor executor{ [](const auto&) -> hermit::public_api::HttpResponseData
    {
        ADD_FAILURE() << "Ambiguous JSON reached transport";
        return {};
    } };
    EXPECT_THROW(hermit::llm::MakeApiRequest(cfg, executor), std::invalid_argument);
    cfg.llm.api_options = R"({"a":{"key":1},"b":{"key":2}})";
    const auto request{ hermit::llm::internal::BuildApiRequestData(cfg, {}) };
    EXPECT_EQ(nlohmann::json::parse(request.body).at("b").at("key"), 2);
}

TEST(backend_contract, identifier_segments_reject_unsafe_components_before_transport)
{
    using hermit::internal::IsSafeIdentifierSegment;
    for (const auto& id : { std::string{}, std::string{"."}, std::string{".."}, std::string{"org/../model"},
             std::string{"a\\b"}, std::string{"a\nb"}, std::string{"a\0b", 3} })
    {
        EXPECT_FALSE(IsSafeIdentifierSegment(id));
        hermit::Config cfg;
        cfg.llm.model = id;
        const hermit::public_api::HttpExecutor executor{ [](const auto&) -> hermit::public_api::HttpResponseData
            { ADD_FAILURE() << "Unsafe ID reached transport"; return {}; } };
        EXPECT_THROW(hermit::llm::GetOpenaiModel(cfg, executor), hermit::CommandLineException);
        cfg.llm.backend_name = "lm-studio";
        EXPECT_ANY_THROW(hermit::llm::ShowModel(cfg, executor));
        cfg.ollama.account_encoded_key = id;
        EXPECT_THROW(hermit::llm::DisconnectOllamaAccount(cfg, executor), hermit::CommandLineException);
        cfg.llm.model_action = "sagemaker-unload";
        cfg.llm.model_action_options = nlohmann::json{{"lora_name", id}}.dump();
        EXPECT_THROW(hermit::llm::ManageVllmLora(cfg, executor), hermit::CommandLineException);
    }
    EXPECT_TRUE(IsSafeIdentifierSegment("publisher/model?revision=1%"));
    hermit::Config cfg;
    cfg.llm.model = "publisher/model?revision=1%";
    int calls{};
    const hermit::public_api::HttpExecutor executor{ [&calls](const auto& request)
    {
        ++calls;
        EXPECT_EQ(request.target, "/v1/models/publisher%2Fmodel%3Frevision=1%25");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"publisher/model?revision=1%","object":"model","created":0,"owned_by":"fixture"})", "application/json" };
    } };
    EXPECT_FALSE(hermit::llm::GetOpenaiModel(cfg, executor).empty());
    EXPECT_EQ(calls, 1);
}

TEST(backend_contract, token_usage_preserves_missing_zero_and_detail_counts)
{
    using namespace hermit::llm::internal;
    const auto openai = ParseOpenAiTokenUsage(nlohmann::json::parse(
        R"({"prompt_tokens":10,"completion_tokens":4,"total_tokens":14,"prompt_tokens_details":{"cached_tokens":0},"completion_tokens_details":{"reasoning_tokens":2}})"));
    EXPECT_EQ(openai.input, 10);
    EXPECT_EQ(openai.output, 4);
    EXPECT_EQ(openai.total, 14);
    EXPECT_EQ(openai.cached_input, 0);
    EXPECT_EQ(openai.reasoning, 2);
    const auto ollama = ParseOllamaTokenUsage(nlohmann::json::parse(R"({"prompt_eval_count":0,"eval_count":3})"));
    EXPECT_EQ(ollama.input, 0);
    EXPECT_EQ(ollama.output, 3);
    EXPECT_FALSE(ollama.total);
    EXPECT_FALSE(ollama.reasoning);
    const auto responses = ParseOpenAiResponsesTokenUsage(nlohmann::json::parse(
        R"({"input_tokens":8,"output_tokens":2,"total_tokens":10,"input_tokens_details":{"cached_tokens":4},"output_tokens_details":{"reasoning_tokens":0}})"));
    EXPECT_EQ(responses.cached_input, 4);
    EXPECT_EQ(responses.reasoning, 0);
    EXPECT_EQ(responses.total, 10);
    EXPECT_THROW(ParseOpenAiTokenUsage(nlohmann::json::parse(
        R"({"prompt_tokens":2,"completion_tokens":3,"total_tokens":4})")), std::invalid_argument);
    EXPECT_THROW(ParseOllamaTokenUsage(nlohmann::json::parse(R"({"eval_count":-1})")), std::invalid_argument);
}

TEST(backend_contract, token_budget_rejects_invalid_counts_and_avoids_overflow)
{
    hermit::Config cfg;
    const auto max = std::numeric_limits<int>::max();
    const auto overflow = hermit::string_utils::TruncateByTokens("first\nsecond", max, cfg, false,
        [max](std::string_view line) { return line == "first" ? max : 1; });
    EXPECT_EQ(overflow.tokens, max);
    EXPECT_EQ(overflow.str, "first");
    EXPECT_THROW(hermit::string_utils::TruncateByTokens("first\nsecond", 5, cfg, false,
        [](std::string_view) { return -1; }), std::runtime_error);
    const auto exact = hermit::string_utils::TruncateByTokens("first\nsecond", 2, cfg, true,
        [](std::string_view) { return 1; });
    EXPECT_EQ(exact.tokens, 2);
    EXPECT_EQ(exact.str, "firstsecond");
}

TEST(backend_contract, prompt_truncation_reserves_generation_budget)
{
    hermit::Config cfg;
    cfg.llm.backend = &cfg.tg;
    cfg.tg.common.truncation_length = 5;
    cfg.tg.common.max_tokens = 2;
    const auto count = [](std::string_view line) { return static_cast<int>(line.size()); };
    EXPECT_EQ(hermit::string_utils::TruncatePromptByConfig("abc\nde", cfg, count), "abc");
    cfg.tg.common.max_tokens = 3;
    EXPECT_EQ(hermit::string_utils::TruncatePromptByConfig("abc\nde", cfg, count), "");
    cfg.tg.common.max_tokens = 5;
    EXPECT_EQ(hermit::string_utils::TruncatePromptByConfig("abc", cfg, count), "");
    cfg.tg.common.max_tokens = 6;
    EXPECT_EQ(hermit::string_utils::TruncatePromptByConfig("abc", cfg, count), "");
    cfg.tg.common.truncation_length = 0;
    EXPECT_EQ(hermit::string_utils::TruncatePromptByConfig("abc\nde", cfg,
        [](std::string_view) -> int { ADD_FAILURE() << "Unknown limit must not count"; return 0; }), "abc\nde");
}

TEST(backend_contract, prompt_truncation_requires_a_backend)
{
    hermit::Config cfg;
    EXPECT_THROW(hermit::string_utils::TruncatePromptByConfig("prompt", cfg), std::invalid_argument);
    EXPECT_THROW(hermit::string_utils::TruncatePromptByConfig("prompt", cfg,
        [](std::string_view) { return 0; }), std::invalid_argument);
}

TEST(backend_contract, prompt_truncation_counts_actual_candidates_and_preserves_newlines)
{
    hermit::Config cfg;
    cfg.llm.backend = &cfg.tg;
    cfg.tg.common.truncation_length = 5;
    cfg.tg.common.max_tokens = 2;
    std::vector<std::string> counted;
    const auto count = [&counted](std::string_view value)
    {
        counted.emplace_back(value);
        if (value == "a\nb") return 3;
        if (value == "a") return 1;
        return 9;
    };
    EXPECT_EQ(hermit::string_utils::TruncatePromptByConfig("a\nb", cfg, count), "a\nb");
    EXPECT_EQ(hermit::string_utils::TruncatePromptByConfig("a\nb\nc", cfg, count), "a\nb");
    EXPECT_EQ(counted, (std::vector<std::string>{ "a\nb", "a\nb\nc", "a\nb" }));
    EXPECT_THROW(hermit::string_utils::TruncatePromptByConfig("x", cfg,
        [](std::string_view) { return -1; }), std::runtime_error);
    cfg.tg.common.max_tokens = std::numeric_limits<int>::min();
    EXPECT_EQ(hermit::string_utils::TruncatePromptByConfig("x", cfg, count), "");
}

TEST(backend_contract, token_count_responses_require_representable_nonnegative_integers)
{
    hermit::Config cfg;
    cfg.tg.openai_compatible = false;
    EXPECT_EQ(cfg.tg.ParseResponseForTokenCount(R"({"length":0})"), 0);
    EXPECT_EQ(cfg.tg.ParseResponseForTokenCount(R"({"length":2147483647})"), std::numeric_limits<int>::max());
    for (const auto* response : { R"({"length":-1})", R"({"length":2147483648})",
        R"({"length":18446744073709551615})", R"({"length":1.5})", R"({"length":"2"})" })
        EXPECT_THROW(cfg.tg.ParseResponseForTokenCount(response), std::invalid_argument);
    cfg.tg.openai_compatible = true;
    EXPECT_THROW(cfg.tg.ParseResponseForTokenCount(R"({"usage":{"prompt_tokens":-1}})"), std::invalid_argument);
    cfg.kc.ollama_compatible = false;
    EXPECT_THROW(cfg.kc.ParseResponseForTokenCount(R"({"value":2147483648})"), std::invalid_argument);
    cfg.kc.ollama_compatible = true;
    EXPECT_THROW(cfg.kc.ParseResponseForTokenCount(R"({"prompt_eval_count":-1})"), std::invalid_argument);
}

TEST(backend_contract, pending_stream_buffer_is_bounded)
{
    std::string buffer;
    hermit::llm::internal::AppendStreamEvent(buffer, "partial");
    EXPECT_EQ(buffer, "partial");
    const std::string oversized(hermit::llm::internal::kMaxPendingEventBytes, 'x');
    EXPECT_THROW(hermit::llm::internal::AppendStreamEvent(buffer, oversized), std::length_error);
    EXPECT_EQ(buffer, "partial");
}

TEST(backend_contract, large_ollama_chunk_with_complete_records_is_not_a_pending_event)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.completions_target = "/api/generate";
    cfg.kc.ollama_compatible = true;
    const std::string fragment(9U * 1024U * 1024U, 'x');
    const std::string chunk{ nlohmann::json{ { "model", "fixture" }, { "created_at", "now" },
        { "response", fragment }, { "done", false } }.dump() + "\n" +
        nlohmann::json{ { "model", "fixture" }, { "created_at", "now" },
            { "response", fragment }, { "done", true } }.dump() + "\n" };
    // Split the same records at an arbitrary transport boundary.
    for (const auto split : { std::size_t{ 0 }, chunk.size() / 2U })
    {
        const hermit::public_api::HttpStreamExecutor executor{ [&](const auto&, const auto& handler)
        {
            EXPECT_TRUE(handler(std::string_view{ chunk }.substr(0, split)));
            EXPECT_TRUE(handler(std::string_view{ chunk }.substr(split)));
            return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson" };
        } };
        EXPECT_EQ(hermit::llm::SendCompletionsRequest(cfg, "hello", cfg.kc, 8, executor), fragment + fragment);
    }
    std::string pending;
    const std::string oversized(hermit::llm::internal::kMaxPendingEventBytes + 1U, 'x');
    EXPECT_THROW(hermit::llm::internal::FeedStreamLines(pending, oversized, [] { return true; }), std::length_error);
}

TEST(backend_contract, failure_classification_never_retries_sent_requests)
{
    using namespace hermit::internal;
    EXPECT_EQ(ClassifyFailure(401, false, false, true).kind, FailureKind::kAuthentication);
    EXPECT_EQ(ClassifyFailure(429, false, true, true).retry, RetryAdvice::kNever);
    EXPECT_EQ(ClassifyFailure(503, false, false, true).retry, RetryAdvice::kOnlyIfIdempotentAndUnsent);
    EXPECT_EQ(ClassifyFailure(0, true, false, false).kind, FailureKind::kTransport);
    EXPECT_EQ(ClassifyFailure(0, true, false, false).retry, RetryAdvice::kNever);
    try
    {
        hermit::public_api::EnsureSuccess({ 429 });
        FAIL() << "Expected HTTP status failure";
    }
    catch (const hermit::HttpStatusException& error)
    {
        const auto* failure = boost::get_error_info<FailureInfo>(error);
        ASSERT_NE(failure, nullptr);
        EXPECT_EQ(failure->kind, FailureKind::kRateLimit);
        EXPECT_EQ(failure->retry, RetryAdvice::kNever);
    }
}

TEST(backend_contract, retry_after_metadata_is_unambiguous_and_never_authorizes_retry)
{
    using namespace hermit::internal;
    using namespace hermit::public_api;
    for (const auto& [headers, expected] : std::vector<std::pair<
        std::vector<std::pair<std::string, std::string>>, bool>>{
        { { { "rEtRy-AfTeR", " 12\t" } }, true },
        { { { "Retry-After", "18446744073709551616" } }, false },
        { { { "Retry-After", "-1" } }, false },
        { { { "Retry-After", "Wed, 21 Oct 2015 07:28:00 GMT" } }, false },
        { { { "Retry-After", "12" }, { "retry-after", "12" } }, false },
        { {}, false } })
    {
        HttpResponseData response;
        response.status_code = 429;
        response.headers = headers;
        try { EnsureSuccess(response); FAIL() << "Expected status failure"; }
        catch (const hermit::HttpStatusException& error)
        {
            const auto* seconds = boost::get_error_info<RetryAfterSeconds>(error);
            EXPECT_EQ(seconds != nullptr, expected);
            if (seconds) EXPECT_EQ(*seconds, 12U);
            const auto* failure = boost::get_error_info<FailureInfo>(error);
            ASSERT_NE(failure, nullptr);
            EXPECT_EQ(failure->retry, RetryAdvice::kNever);
        }
    }
}

TEST(backend_contract, failure_advice_requires_idempotence_and_unsent_request)
{
    using namespace hermit::internal;
    for (const int status : { 401, 403, 400, 429, 500, 503 })
    {
        for (const bool sent : { false, true })
        {
            for (const bool idempotent : { false, true })
            {
                SCOPED_TRACE(status);
                SCOPED_TRACE(sent);
                SCOPED_TRACE(idempotent);
                const auto failure = ClassifyFailure(status, false, sent, idempotent);
                const bool may_retry{ !sent && idempotent && (status == 429 || status >= 500) };
                EXPECT_EQ(failure.retry, may_retry ? RetryAdvice::kOnlyIfIdempotentAndUnsent : RetryAdvice::kNever);
            }
        }
    }
    EXPECT_EQ(ClassifyFailure(0, true, true, true).retry, RetryAdvice::kNever);
    EXPECT_EQ(ClassifyFailure(0, true, false, true).retry, RetryAdvice::kOnlyIfIdempotentAndUnsent);
}

TEST(backend_contract, header_conflicts_are_rejected_without_partial_updates)
{
    hermit::public_api::HttpRequestData request;
    request.options.authorization = "Bearer fixture";
    for (const auto headers : {
        R"({"authorization":"other"})", R"({"X-Test":"a","x-test":"b"})", R"({"X-Test":"a","X-Test":"b"})",
        R"({"Host":"other"})", R"({"X-Test":"a\r\nb"})" })
    {
        EXPECT_THROW(hermit::public_api::AddHttpHeaders(headers, request), std::invalid_argument);
        EXPECT_TRUE(request.headers.empty());
        EXPECT_EQ(request.options.authorization, "Bearer fixture");
    }
    hermit::public_api::AddHttpHeaders(R"({"X-Proxy-Token":"fixture"})", request);
    EXPECT_EQ(request.headers.size(), 1U);
    EXPECT_THROW(hermit::public_api::AddHttpHeaders(R"({"x-proxy-token":"other"})", request), std::invalid_argument);
    EXPECT_EQ(request.headers.at("X-Proxy-Token"), "fixture");
    auto tcp_request = hermit::Tcp::MakePostJsonRequest("localhost", "/", "{}");
    tcp_request.set(boost::beast::http::field::authorization, "Bearer fixture");
    EXPECT_THROW(hermit::public_api::AddHttpHeaders(R"({"Authorization":"other"})", tcp_request), std::invalid_argument);
    EXPECT_EQ(tcp_request[boost::beast::http::field::authorization], "Bearer fixture");
}

TEST(backend_contract, many_headers_preserve_case_insensitive_conflict_checks)
{
    hermit::public_api::HttpRequestData request;
    nlohmann::json additions = nlohmann::json::object();
    for (std::size_t index{}; index < 512; ++index)
    {
        request.headers.emplace("X-Existing-" + std::to_string(index), "existing");
        additions["X-New-" + std::to_string(index)] = "new";
    }
    nlohmann::json conflicting = additions;
    conflicting["x-existing-511"] = "conflict";
    EXPECT_THROW(hermit::public_api::AddHttpHeaders(conflicting.dump(), request), std::invalid_argument);
    EXPECT_EQ(request.headers.size(), 512U);
    hermit::public_api::AddHttpHeaders(additions.dump(), request);
    EXPECT_EQ(request.headers.size(), 1024U);
}

TEST(backend_contract, model_lists_preserve_transport_options_and_failures_across_backends)
{
    struct Case { const char* backend; const char* target; const char* response; };
    for (const Case& item : { Case{ "text-generation-webui", "/v1/internal/model/list", R"({"model_names":[]})" },
        Case{ "koboldcpp", "/api/tags", R"({"models":[]})" },
        Case{ "llama-cpp", "/models", R"({"data":[]})" } })
    {
        SCOPED_TRACE(item.backend);
        hermit::Config cfg;
        cfg.llm.backend_name = item.backend;
        cfg.llm.models_target = item.target;
        cfg.backend_connection.host = "fixture";
        cfg.backend_connection.port = "1234";
        cfg.timeout_connect = 2;
        cfg.timeout_request = 7;
        int calls{};
        const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
        {
            ++calls;
            EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.host, "fixture");
            EXPECT_EQ(request.port, "1234");
            EXPECT_EQ(request.target, item.target);
            EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
            EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
            return hermit::public_api::HttpResponseData{ calls == 1 ? 200 : 401, item.response };
        } };
        EXPECT_EQ(hermit::llm::ListModels(cfg, executor), item.response);
        EXPECT_THROW(hermit::llm::ListModels(cfg, executor), hermit::HttpStatusException);
        EXPECT_EQ(calls, 2);
    }
}

TEST(backend_contract, parallel_embedding_requests_keep_configuration_isolated)
{
    const auto run = [](std::string model, std::string key)
    {
        hermit::Config cfg;
        cfg.llm.backend_name = "ollama";
        cfg.llm.embedding_target = "/api/embed";
        cfg.llm.model = model;
        cfg.llm.prompt = "sample";
        cfg.backend_connection.api_key = key;
        const hermit::public_api::HttpExecutor executor{ [&model, &key](const auto& request)
        {
            EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), model);
            EXPECT_EQ(request.options.authorization, "Bearer " + key);
            return hermit::public_api::HttpResponseData{ 200,
                R"({"model":"fixture","embeddings":[[0.1]],"total_duration":1,"load_duration":0,"prompt_eval_count":1})",
                "application/json" };
        } };
        return hermit::llm::CreateEmbeddings(cfg, executor);
    };
    auto first = std::async(std::launch::async, run, "first", "key-one");
    auto second = std::async(std::launch::async, run, "second", "key-two");
    EXPECT_FALSE(first.get().empty());
    EXPECT_FALSE(second.get().empty());
}

TEST(backend_contract, embedding_connections_keep_endpoint_and_timeouts_separate)
{
    hermit::Config first;
    first.llm.backend_name = "ollama";
    first.llm.embedding_target = "/api/embed";
    first.llm.model = "fixture";
    first.llm.prompt = "sample";
    first.backend_connection.host = "first.example";
    first.backend_connection.port = "1234";
    first.backend_connection.api_key = "first-key";
    first.timeout_connect = 2;
    first.timeout_request = 7;
    hermit::Config second;
    second.llm.backend_name = "ollama";
    second.llm.model = "fixture";
    second.llm.prompt = "sample";
    second.llm.embedding_target = "/custom/embed";
    second.backend_connection.host = "second.example";
    second.backend_connection.port = "5678";
    second.backend_connection.api_key = "second-key";
    second.timeout_connect = 4;
    second.timeout_request = 11;
    int calls{};
    const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
    {
        ++calls;
        const bool is_first{ request.host == "first.example" };
        EXPECT_EQ(request.host, is_first ? "first.example" : "second.example");
        EXPECT_EQ(request.port, is_first ? "1234" : "5678");
        EXPECT_EQ(request.target, is_first ? "/api/embed" : "/custom/embed");
        EXPECT_EQ(request.options.authorization, is_first ? "Bearer first-key" : "Bearer second-key");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ is_first ? 2 : 4 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ is_first ? 7 : 11 });
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model":"fixture","embeddings":[[0.1]],"total_duration":1,"load_duration":0,"prompt_eval_count":1})",
            "application/json" };
    } };
    EXPECT_FALSE(hermit::llm::CreateEmbeddings(first, executor).empty());
    EXPECT_FALSE(hermit::llm::CreateEmbeddings(second, executor).empty());
    EXPECT_EQ(calls, 2);
}

TEST(backend_contract, lmstudio_model_state_is_only_observed_on_explicit_list)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lm-studio";
    cfg.llm.models_target = "/api/v1/models";
    const std::string unloaded{ R"({"models":[{"type":"llm","publisher":"p","key":"catalog/model","display_name":"Model","quantization":null,"size_bytes":1,"params_string":null,"loaded_instances":[],"max_context_length":4096,"format":"gguf"}]})" };
    auto loaded = nlohmann::json::parse(unloaded);
    loaded["models"][0]["loaded_instances"] = nlohmann::json::array({
        { { "id", "instance-a" }, { "config", { { "context_length", 2048 } } } },
        { { "id", "instance-b" }, { "config", { { "context_length", 4096 } } } } });
    std::vector<std::string> targets;
    bool list_failed{};
    const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
    {
        targets.push_back(request.target);
        if (request.target == "/api/v1/models")
        {
            if (list_failed) return hermit::public_api::HttpResponseData{ 503, "" };
            return hermit::public_api::HttpResponseData{ 200, targets.size() == 1 ? unloaded : loaded.dump() };
        }
        if (request.target == "/api/v1/models/load")
            return hermit::public_api::HttpResponseData{ 200,
                R"({"type":"llm","instance_id":"instance-b","load_time_seconds":1,"status":"loaded"})" };
        if (request.target == "/api/v1/models/unload")
            return hermit::public_api::HttpResponseData{ 200, R"({"instance_id":"instance-a"})" };
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"already_downloaded"})" };
    } };
    const auto initial = hermit::llm::ListModels(cfg, executor);
    cfg.llm.model_action = "load";
    cfg.llm.model_action_options = R"({"model":"catalog/model"})";
    EXPECT_FALSE(hermit::llm::ManageLmstudioModel(cfg, executor).empty());
    cfg.llm.model_action = "unload";
    cfg.llm.model_action_options = R"({"instance_id":"instance-a"})";
    EXPECT_FALSE(hermit::llm::ManageLmstudioModel(cfg, executor).empty());
    cfg.llm.model_action = "download";
    cfg.llm.model_action_options = R"({"model":"catalog/model"})";
    EXPECT_FALSE(hermit::llm::ManageLmstudioModel(cfg, executor).empty());
    EXPECT_EQ(targets, (std::vector<std::string>{ "/api/v1/models", "/api/v1/models/load",
        "/api/v1/models/unload", "/api/v1/models/download" }));
    EXPECT_TRUE(nlohmann::json::parse(initial).at("models")[0].at("loaded_instances").empty());
    const auto refreshed = nlohmann::json::parse(hermit::llm::ListModels(cfg, executor));
    EXPECT_EQ(refreshed.at("models")[0].at("loaded_instances").size(), 2U);
    EXPECT_EQ(refreshed.at("models")[0].at("loaded_instances")[1].at("id"), "instance-b");
    cfg.llm.api_options = R"({"model":"instance-b","input":"fixture"})";
    const hermit::public_api::HttpExecutor chat_executor{ [](const auto& request)
    {
        EXPECT_EQ(request.target, "/api/v1/chat");
        EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "instance-b");
        return hermit::public_api::HttpResponseData{ 200,
            R"({"model_instance_id":"instance-b","output":[],"stats":{"input_tokens":1,"total_output_tokens":0,"reasoning_output_tokens":0,"tokens_per_second":0,"time_to_first_token_seconds":0}})" };
    } };
    EXPECT_FALSE(hermit::llm::CreateLmstudioChat(cfg, chat_executor).empty());
    list_failed = true;
    EXPECT_THROW(hermit::llm::ListModels(cfg, executor), hermit::HttpStatusException);
    EXPECT_EQ(targets.size(), 6U);
}

TEST(backend_contract, model_list_observes_external_changes_only_on_new_query)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lm-studio";
    cfg.llm.models_target = "/api/v1/models";
    int calls{};
    const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
    {
        EXPECT_EQ(request.target, "/api/v1/models");
        ++calls;
        const std::string instance{ calls == 1 ? "external-a" : "external-b" };
        auto response = nlohmann::json::parse(
            R"({"models":[{"type":"llm","publisher":"p","key":"catalog/model","display_name":"Model","quantization":null,"size_bytes":1,"params_string":null,"loaded_instances":[],"max_context_length":4096,"format":"gguf"}]})");
        response["models"][0]["loaded_instances"].push_back({ { "id", instance }, { "config", { { "context_length", 2048 } } } });
        return hermit::public_api::HttpResponseData{ 200, response.dump() };
    } };
    const auto first = nlohmann::json::parse(hermit::llm::ListModels(cfg, executor));
    const auto second = nlohmann::json::parse(hermit::llm::ListModels(cfg, executor));
    EXPECT_EQ(first.at("models")[0].at("loaded_instances")[0].at("id"), "external-a");
    EXPECT_EQ(second.at("models")[0].at("loaded_instances")[0].at("id"), "external-b");
    EXPECT_EQ(calls, 2);
}

TEST(backend_contract, failed_model_refresh_preserves_previous_observation_without_retry)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "lm-studio";
    cfg.llm.models_target = "/api/v1/models";
    cfg.llm.model_action = "unload";
    cfg.llm.model_action_options = R"({"instance_id":"instance-a"})";
    std::vector<std::string> targets;
    int list_calls{};
    const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
    {
        targets.push_back(request.target);
        if (request.target == "/api/v1/models")
        {
            if (++list_calls == 1)
                return hermit::public_api::HttpResponseData{ 200,
                    R"({"models":[{"type":"llm","publisher":"p","key":"catalog/model","display_name":"Model","quantization":null,"size_bytes":1,"params_string":null,"loaded_instances":[{"id":"instance-a","config":{"context_length":2048}}],"max_context_length":4096,"format":"gguf"}]})" };
            return hermit::public_api::HttpResponseData{ 503, "" };
        }
        EXPECT_EQ(request.target, "/api/v1/models/unload");
        return hermit::public_api::HttpResponseData{ 200, R"({"instance_id":"instance-a"})" };
    } };
    const std::string previous{ hermit::llm::ListModels(cfg, executor) };
    EXPECT_FALSE(hermit::llm::ManageLmstudioModel(cfg, executor).empty());
    EXPECT_THROW(hermit::llm::ListModels(cfg, executor), hermit::HttpStatusException);
    EXPECT_EQ(targets, (std::vector<std::string>{ "/api/v1/models", "/api/v1/models/unload", "/api/v1/models" }));
    EXPECT_EQ(nlohmann::json::parse(previous).at("models")[0].at("loaded_instances")[0].at("id"), "instance-a");
}

TEST(backend_contract, model_action_does_not_claim_or_refresh_list_state)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.model_action = "copy";
    cfg.llm.model_action_options = R"({"source":"source:tag","destination":"alias:tag"})";
    std::vector<std::string> targets;
    const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
    {
        targets.push_back(request.target);
        EXPECT_EQ(nlohmann::json::parse(request.body).at("destination"), "alias:tag");
        return hermit::public_api::HttpResponseData{ 200, R"({"status":"success"})", "application/json" };
    } };
    EXPECT_EQ(hermit::llm::ManageOllamaModel(cfg, executor), R"({"status":"success"})");
    ASSERT_EQ(targets.size(), 1U);
    EXPECT_EQ(targets.front(), "/api/copy");

    int failures{};
    const hermit::public_api::HttpExecutor failed{ [&](const auto&)
    {
        ++failures;
        return hermit::public_api::HttpResponseData{ 503, "", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::ManageOllamaModel(cfg, failed), std::exception);
    EXPECT_EQ(failures, 1);
}

TEST(backend_contract, model_action_builders_preserve_effects_and_transport)
{
    using namespace hermit::llm::internal;
    using hermit::public_api::HttpMethod;
    hermit::Config cfg;
    cfg.backend_connection.api_key = "fixture-token";
    cfg.timeout_connect = 2;
    cfg.timeout_request = 7;
    for (const auto& [action, body, target, method] : std::vector<std::tuple<std::string, std::string, std::string, HttpMethod>>{
        { "copy", R"({"source":"a","destination":"b"})", "/api/copy", HttpMethod::kPost },
        { "delete", R"({"model":"a"})", "/api/delete", HttpMethod::kDelete },
        { "pull", R"({"model":"a"})", "/api/pull", HttpMethod::kPost },
        { "push", R"({"model":"a"})", "/api/push", HttpMethod::kPost } })
    {
        SCOPED_TRACE(action);
        cfg.llm.model_action = action;
        cfg.llm.model_action_options = body;
        const auto request{ BuildOllamaModelActionRequest(cfg) };
        EXPECT_EQ(request.target, target);
        EXPECT_EQ(request.method, method);
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(body));
        EXPECT_EQ(request.options.authorization, "Bearer fixture-token");
        EXPECT_EQ(request.options.connect_timeout, std::chrono::seconds{ 2 });
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        const hermit::public_api::HttpExecutor executor{ [&request](const auto& actual)
        {
            EXPECT_EQ(actual.target, request.target);
            EXPECT_EQ(actual.method, request.method);
            EXPECT_EQ(actual.body, request.body);
            return hermit::public_api::HttpResponseData{ 200, R"({"status":"success"})" };
        } };
        EXPECT_FALSE(hermit::llm::ManageOllamaModel(cfg, executor).empty());
    }
    cfg.llm.model_action = "download-status";
    cfg.llm.model_action_options = R"({"job_id":"job 1"})";
    const auto status{ BuildLmStudioModelActionRequest(cfg) };
    EXPECT_EQ(status.method, HttpMethod::kGet);
    EXPECT_EQ(status.target, "/api/v1/models/download/status/job%201");
    EXPECT_TRUE(status.body.empty());
    cfg.llm.model_action_options = R"({"job_id":".."})";
    EXPECT_THROW(BuildLmStudioModelActionRequest(cfg), hermit::CommandLineException);
    cfg.llm.model_action = "delete";
    cfg.llm.model_action_options = R"({"model":""})";
    EXPECT_THROW(BuildOllamaModelActionRequest(cfg), hermit::CommandLineException);
}

TEST(backend_contract, llamacpp_model_requests_encode_query_and_validate_actions)
{
    using namespace hermit::llm::internal;
    using hermit::public_api::HttpMethod;
    hermit::Config cfg;
    cfg.llm.model_action = "delete";
    cfg.llm.model = "folder/model + name";
    cfg.llm.model_action_options = R"({"sidecar":"mmproj"})";
    const auto request{ BuildLlamaCppModelActionRequest(cfg) };
    EXPECT_EQ(request.method, HttpMethod::kDelete);
    EXPECT_TRUE(request.body.empty());
    EXPECT_NE(request.target.find("sidecar=mmproj"), std::string::npos);
    EXPECT_NE(request.target.find("%2B"), std::string::npos);
    const hermit::public_api::HttpExecutor executor{ [&request](const auto& actual)
    {
        EXPECT_EQ(actual.target, request.target);
        EXPECT_EQ(actual.method, request.method);
        return hermit::public_api::HttpResponseData{ 200, R"({"success":true})" };
    } };
    EXPECT_FALSE(hermit::llm::DeleteLlamaCppModel(cfg, executor).empty());
    cfg.llm.model_action_options = R"({"sidecar":"unknown"})";
    EXPECT_THROW(BuildLlamaCppModelActionRequest(cfg), hermit::CommandLineException);
    cfg.llm.model_action = "download";
    EXPECT_THROW(BuildLlamaCppModelActionRequest(cfg), hermit::CommandLineException);
    cfg.llm.model.clear();
    cfg.llm.model_action_options = R"({"model":"repo/model","sidecars":["mtp"]})";
    const auto download{ BuildLlamaCppModelActionRequest(cfg) };
    EXPECT_EQ(download.method, HttpMethod::kPost);
    EXPECT_EQ(download.target, "/models");
    EXPECT_EQ(nlohmann::json::parse(download.body).at("sidecars"), nlohmann::json::array({ "mtp" }));
    cfg.llm.model_action = "unload";
    EXPECT_THROW(BuildLlamaCppModelActionRequest(cfg), hermit::CommandLineException);
}

TEST(backend_contract, lmstudio_chat_stream_and_buffered_requests_share_validation)
{
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"fixture","input":"hello","stream":true})";
    cfg.backend_connection.api_key = "fixture-token";
    int calls{};
    const hermit::public_api::HttpStreamExecutor stream{ [&](const auto& request, const auto&)
    {
        ++calls;
        EXPECT_EQ(request.target, "/api/v1/chat");
        EXPECT_EQ(request.options.authorization, "Bearer fixture-token");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(cfg.llm.api_options));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream", true };
    } };
    const hermit::public_api::HttpStreamHandler handler{ [](std::string_view) { return false; } };
    const hermit::public_api::HttpExecutor buffered{ [&](const auto& request)
    {
        ++calls;
        EXPECT_EQ(request.target, "/api/v1/chat");
        EXPECT_EQ(nlohmann::json::parse(request.body), nlohmann::json::parse(cfg.llm.api_options));
        return hermit::public_api::HttpResponseData{ 503, "" };
    } };
    EXPECT_TRUE(hermit::llm::CreateLmstudioChat(cfg, buffered, stream, handler).empty());
    cfg.llm.api_options = R"({"model":"","input":"hello","stream":true})";
    EXPECT_THROW(hermit::llm::CreateLmstudioChat(cfg, buffered, stream, handler), hermit::CommandLineException);
    cfg.llm.api_options = R"({"model":"fixture","input":"hello","stream":"true"})";
    EXPECT_THROW(hermit::llm::CreateLmstudioChat(cfg, buffered, stream, handler), hermit::CommandLineException);
    EXPECT_EQ(calls, 1);
}

TEST(backend_contract, openai_input_token_count_accepts_unsigned_and_rejects_negative)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_options = R"({"model":"fixture","input":"hello"})";
    for (const auto& [count, valid] : std::vector<std::pair<std::string, bool>>{
        { "0", true }, { "18446744073709551615", true }, { "-1", false }, { "1.5", false } })
    {
        const hermit::public_api::HttpExecutor executor{ [&count](const auto&)
        {
            return hermit::public_api::HttpResponseData{ 200,
                R"({"object":"response.input_tokens","input_tokens":)" + count + "}", "application/json" };
        } };
        if (valid) EXPECT_FALSE(hermit::llm::CountOpenAiResponseInputTokens(cfg, executor).empty());
        else EXPECT_THROW(hermit::llm::CountOpenAiResponseInputTokens(cfg, executor), hermit::CommandLineException);
    }
}

TEST(backend_contract, structured_response_preserves_refusal_and_incomplete_status)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_options = R"({"model":"fixture","input":"hello","text":{"format":{"type":"json_schema","name":"result","schema":{"type":"object"}}}})";
    for (const auto response : {
        R"({"id":"resp-1","status":"completed","output":[{"type":"message","content":[{"type":"refusal","refusal":"declined"}]}]})",
        R"({"id":"resp-2","status":"incomplete","incomplete_details":{"reason":"max_output_tokens"},"output":[]})" })
    {
        int calls{};
        const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
        {
            ++calls;
            const auto body = nlohmann::json::parse(request.body);
            EXPECT_EQ(body.at("text").at("format").at("type"), "json_schema");
            return hermit::public_api::HttpResponseData{ 200, response, "application/json" };
        } };
        EXPECT_EQ(hermit::llm::CreateOpenAiResponse(cfg, executor), response);
        EXPECT_EQ(calls, 1);
    }
}

TEST(backend_contract, vllm_response_access_validates_target_and_result)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_options = R"({"response_id":"resp_123"})";
    cfg.http_headers = R"({"X-Proxy-Token":"fixture"})";
    for (const bool cancel : { false, true })
    {
        int calls{};
        const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
        {
            ++calls;
            EXPECT_EQ(request.method, cancel ? hermit::public_api::HttpMethod::kPost : hermit::public_api::HttpMethod::kGet);
            EXPECT_EQ(request.target, cancel ? "/v1/responses/resp_123/cancel" : "/v1/responses/resp_123");
            EXPECT_TRUE(request.body.empty());
            EXPECT_EQ(request.headers.at("X-Proxy-Token"), "fixture");
            return hermit::public_api::HttpResponseData{ 200,
                R"({"id":"resp_123","status":"cancelled","output":[]})", "application/json" };
        } };
        EXPECT_FALSE((cancel ? hermit::llm::CancelVllmResponse(cfg, executor)
                             : hermit::llm::GetVllmResponse(cfg, executor)).empty());
        EXPECT_EQ(calls, 1);
    }
    const hermit::public_api::HttpExecutor no_request{ [](const auto&)
    {
        ADD_FAILURE() << "invalid response ID must not reach transport";
        return hermit::public_api::HttpResponseData{};
    } };
    for (const auto body : { R"({"response_id":"../other"})", R"({"response_id":""})",
        R"({"response_id":"ok","extra":1})", R"({"response_id":42})" })
    {
        cfg.llm.api_options = body;
        EXPECT_THROW(hermit::llm::GetVllmResponse(cfg, no_request), hermit::CommandLineException);
    }
    cfg.llm.api_options = R"({"response_id":"resp_123"})";
    const hermit::public_api::HttpExecutor wrong_result{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"other","status":"completed","output":[]})", "application/json" };
    } };
    EXPECT_THROW(hermit::llm::GetVllmResponse(cfg, wrong_result), hermit::CommandLineException);
    EXPECT_THROW(hermit::llm::CancelVllmResponse(cfg, wrong_result), hermit::CommandLineException);
    const hermit::public_api::HttpExecutor not_cancelled{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200,
            R"({"id":"resp_123","status":"completed","output":[]})", "application/json" };
    } };
    EXPECT_NO_THROW(hermit::llm::GetVllmResponse(cfg, not_cancelled));
    EXPECT_THROW(hermit::llm::CancelVllmResponse(cfg, not_cancelled), hermit::CommandLineException);
}

TEST(backend_contract, vllm_response_retrieval_stream_validates_cursor_and_terminal_event)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_options = R"({"response_id":"resp_123","stream":true,"starting_after":2})";
    const hermit::public_api::HttpExecutor unused{ [](const auto&) { return hermit::public_api::HttpResponseData{}; } };
    const std::string event{ "event: response.completed\ndata: {\"type\":\"response.completed\",\"response\":{\"id\":\"resp_123\",\"output\":[]}}\n\n" };
    const hermit::public_api::HttpStreamExecutor stream{ [&](const auto& request, const auto& handler)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kGet);
        EXPECT_EQ(request.target, "/v1/responses/resp_123?stream=true&starting_after=2");
        handler(event);
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    std::string received;
    const hermit::public_api::HttpStreamHandler handler{ [&](std::string_view chunk) { received += chunk; return true; } };
    EXPECT_TRUE(hermit::llm::GetVllmResponse(cfg, unused, stream, handler).empty());
    EXPECT_EQ(received, event);
    cfg.llm.api_options = R"({"response_id":"resp_123","starting_after":2})";
    EXPECT_THROW(hermit::llm::GetVllmResponse(cfg, unused), hermit::CommandLineException);
    cfg.llm.api_options = R"({"response_id":"resp_123","stream":true,"starting_after":-1})";
    EXPECT_THROW(hermit::llm::GetVllmResponse(cfg, unused, stream, handler), hermit::CommandLineException);
    const hermit::public_api::HttpStreamExecutor incomplete{ [](const auto&, const auto& consume)
    {
        consume("data: {\"type\":\"response.created\"}\n\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    cfg.llm.api_options = R"({"response_id":"resp_123","stream":true})";
    EXPECT_THROW(hermit::llm::GetVllmResponse(cfg, unused, incomplete, handler), hermit::CommandLineException);
}

TEST(backend_contract, interleaved_tool_arguments_are_forwarded_without_reordering)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/chat/completions";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_options = R"({"model":"fixture","messages":[{"role":"user","content":"hello"}],"stream":true})";
    const std::string stream =
        R"(data: {"choices":[{"index":0,"delta":{"tool_calls":[{"index":0,"id":"a","type":"function","function":{"name":"one","arguments":"{"}},{"index":1,"id":"b","type":"function","function":{"name":"two","arguments":"{"}}]},"finish_reason":null}]})" "\n\n"
        R"(data: {"choices":[{"index":0,"delta":{"tool_calls":[{"index":1,"function":{"arguments":"}"}},{"index":0,"function":{"arguments":"}"}}]},"finish_reason":null}]})" "\n\n"
        R"(data: {"choices":[{"index":0,"delta":{},"finish_reason":"tool_calls"}]})" "\n\n"
        "data: [DONE]\n\n";
    const hermit::public_api::HttpStreamExecutor executor{ [&](const auto&, const auto& handler)
    {
        for (const char character : stream) EXPECT_TRUE(handler(std::string_view{ &character, 1 }));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    std::string received;
    EXPECT_NO_THROW(hermit::llm::StreamApiRequest(cfg, executor, [&](std::string_view chunk)
    {
        received.append(chunk);
        return true;
    }));
    EXPECT_EQ(received, stream);
}

TEST(backend_contract, stream_rejects_duplicate_choice_indexes_within_a_chunk)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/chat/completions";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_options = R"({"model":"fixture","messages":[{"role":"user","content":"hello"}],"stream":true})";
    const hermit::public_api::HttpStreamExecutor executor{ [](const auto&, const auto& handler)
    {
        handler("data: {\"choices\":[{\"index\":0,\"delta\":{}},{\"index\":0,\"delta\":{}}]}\n\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    bool forwarded{};
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, executor, [&](std::string_view)
        { forwarded = true; return true; }), hermit::CommandLineException);
    EXPECT_FALSE(forwarded);
}

TEST(backend_contract, stream_rejects_duplicate_tool_indexes_within_a_delta)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.api_method = "POST";
    cfg.llm.api_path = "/v1/chat/completions";
    cfg.llm.api_content_type = "application/json";
    cfg.llm.api_options = R"({"model":"fixture","messages":[{"role":"user","content":"hello"}],"stream":true})";
    const hermit::public_api::HttpStreamExecutor executor{ [](const auto&, const auto& handler)
    {
        handler("data: {\"choices\":[{\"index\":0,\"delta\":{\"tool_calls\":[{\"index\":1},{\"index\":1}]}}]}\n\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    bool forwarded{};
    EXPECT_THROW(hermit::llm::StreamApiRequest(cfg, executor, [&](std::string_view)
        { forwarded = true; return true; }), hermit::CommandLineException);
    EXPECT_FALSE(forwarded);
}

TEST(backend_contract, embedding_request_builder_is_repeatable_and_preserves_config)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.embedding_target = "/api/embed";
    cfg.llm.model = "fixture";
    cfg.llm.embedding_inputs = { "first", "second" };
    cfg.llm.embedding_options = R"({"truncate":false})";
    const auto first = hermit::llm::internal::BuildEmbeddingRequest(cfg);
    const auto second = hermit::llm::internal::BuildEmbeddingRequest(cfg);
    EXPECT_EQ(first.body, second.body);
    EXPECT_EQ(first.target, "/api/embed");
    EXPECT_EQ(nlohmann::json::parse(first.body), nlohmann::json::parse(
        R"({"model":"fixture","input":["first","second"],"truncate":false})"));
    EXPECT_EQ(cfg.llm.embedding_options, R"({"truncate":false})");
}

TEST(backend_contract, embedding_capabilities_match_request_inputs)
{
    using namespace hermit::llm::internal;
    for (const auto& contract : kEmbeddingContracts)
    {
        SCOPED_TRACE(std::string{ contract.backend } + std::string{ contract.target });
        ASSERT_NE(FindEmbeddingContract(contract.backend, contract.target), nullptr);
        if (contract.batch == Capability::kConditional) EXPECT_FALSE(contract.condition.empty());
        hermit::Config cfg;
        cfg.llm.backend_name = contract.backend;
        cfg.llm.embedding_target = contract.target;
        cfg.llm.model = "fixture";
        cfg.llm.prompt = "text";
        const auto request = BuildEmbeddingRequest(cfg);
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_EQ(request.target, contract.target);
        EXPECT_EQ(body.at(std::string{ contract.input_field }), "text");
    }
    EXPECT_EQ(FindEmbeddingContract("unknown", "/embedding"), nullptr);
}

TEST(backend_contract, embedding_contract_rejects_missing_required_model_and_preserves_single_input_limits)
{
    using namespace hermit::llm::internal;
    for (const auto& contract : kEmbeddingContracts)
    {
        SCOPED_TRACE(std::string{ contract.backend } + std::string{ contract.target });
        hermit::Config cfg;
        cfg.llm.backend_name = contract.backend;
        cfg.llm.embedding_target = contract.target;
        cfg.llm.prompt = "text";
        if (contract.model_required) EXPECT_ANY_THROW(BuildEmbeddingRequest(cfg));
        cfg.llm.model = "fixture";
        cfg.llm.prompt.clear();
        cfg.llm.embedding_inputs = { "one", "two" };
        if (contract.batch == Capability::kUnsupported) EXPECT_ANY_THROW(BuildEmbeddingRequest(cfg));
        else
        {
            const auto request = BuildEmbeddingRequest(cfg);
            const auto body = nlohmann::json::parse(request.body);
            EXPECT_EQ(body.at(std::string{ contract.input_field }).size(), 2);
        }
    }
}

TEST(backend_contract, tokenizer_extensions_preserve_unknown_fields_and_reject_input_collisions)
{
    for (const auto& contract : hermit::llm::internal::kTokenContracts)
    {
        SCOPED_TRACE(contract.backend);
        hermit::Config cfg;
        cfg.llm.backend_name = contract.backend;
        cfg.llm.model = "fixture";
        cfg.llm.prompt = "sample";
        cfg.llm.tokenize_options = R"({"vendor_option":{"mode":"test"}})";
        const auto request{ hermit::llm::internal::BuildTokenizeRequest(cfg) };
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("vendor_option").at("mode"), "test");
        EXPECT_EQ(body.at(std::string{ contract.text_field }), "sample");
        nlohmann::json collision = nlohmann::json::object();
        collision[std::string{ contract.text_field }] = "override";
        cfg.llm.tokenize_options = collision.dump();
        int calls{};
        const hermit::public_api::HttpExecutor executor{ [&calls](const auto&)
        {
            ++calls;
            return hermit::public_api::HttpResponseData{};
        } };
        EXPECT_THROW(hermit::llm::Tokenize(cfg, executor), hermit::CommandLineException);
        EXPECT_EQ(calls, 0);
        cfg.llm.tokenize_options = R"({"messages":[{"role":"user","content":"other"}]})";
        EXPECT_THROW(hermit::llm::Tokenize(cfg, executor), hermit::CommandLineException);
        EXPECT_EQ(calls, 0);
    }
}

TEST(backend_contract, embedding_extensions_preserve_unknown_fields_and_reject_reserved_fields)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.llm.model = "fixture";
    cfg.llm.prompt = "text";
    cfg.llm.embedding_options = R"({"vendor_option":{"mode":"test"},"encoding_format":"float"})";
    const auto body = nlohmann::json::parse(hermit::llm::internal::BuildEmbeddingRequest(cfg).body);
    EXPECT_EQ(body.at("vendor_option").at("mode"), "test");
    EXPECT_EQ(body.at("input"), "text");
    EXPECT_EQ(body.at("model"), "fixture");
    for (const auto* options : { R"({"model":"other"})", R"({"input":"other"})", R"({"content":"other"})", "[]" })
    {
        SCOPED_TRACE(options);
        cfg.llm.embedding_options = options;
        EXPECT_THROW(hermit::llm::internal::BuildEmbeddingRequest(cfg), hermit::CommandLineException);
    }
}

TEST(backend_contract, legacy_ollama_embedding_rejects_prompt_override)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.embedding_target = "/api/embeddings";
    cfg.llm.model = "fixture";
    cfg.llm.prompt = "original";
    cfg.llm.embedding_options = R"({"prompt":"replacement"})";
    EXPECT_THROW(hermit::llm::internal::BuildEmbeddingRequest(cfg), hermit::CommandLineException);
    cfg.llm.embedding_options = R"({"keep_alive":"5m"})";
    const auto body = nlohmann::json::parse(hermit::llm::internal::BuildEmbeddingRequest(cfg).body);
    EXPECT_EQ(body.at("prompt"), "original");
    EXPECT_EQ(body.at("keep_alive"), "5m");
}

TEST(backend_contract, embedding_override_rejects_other_input_fields)
{
    hermit::Config cfg;
    cfg.llm.model = "fixture";
    cfg.llm.backend_name = "ollama";
    cfg.llm.embedding_target = "/api/embed";
    cfg.llm.embedding_options = R"({"input":"text","content":"other"})";
    EXPECT_THROW(hermit::llm::internal::BuildEmbeddingRequest(cfg), hermit::CommandLineException);
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.embedding_target = "/embedding";
    cfg.llm.embedding_options = R"({"content":"text","input":"other"})";
    EXPECT_THROW(hermit::llm::internal::BuildEmbeddingRequest(cfg), hermit::CommandLineException);
}

TEST(backend_contract, tokenize_preserves_unicode_and_rejects_invalid_utf8_before_send)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    // UTF-8 for a Japanese character, a combining accent, and an emoji.
    cfg.llm.prompt = "\xE6\x97\xA5 e\xCC\x81 \xF0\x9F\x98\x80\r\n";
    int calls{};
    const hermit::public_api::HttpExecutor executor{ [&cfg, &calls](const auto& request)
    {
        ++calls;
        EXPECT_EQ(nlohmann::json::parse(request.body).at("prompt"), cfg.llm.prompt);
        return hermit::public_api::HttpResponseData{ 200, R"({"count":1,"max_model_len":8,"tokens":[1]})" };
    } };
    EXPECT_FALSE(hermit::llm::Tokenize(cfg, executor).empty());
    EXPECT_EQ(calls, 1);
    cfg.llm.prompt = std::string{ "\xC3", 1 };
    EXPECT_THROW(hermit::llm::Tokenize(cfg, executor), nlohmann::json::type_error);
    EXPECT_EQ(calls, 1);
}

TEST(backend_contract, embedding_indices_must_identify_each_input_once)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.llm.model = "fixture";
    cfg.llm.embedding_inputs = { "first", "second" };
    auto response = nlohmann::json::parse(R"({"object":"list","model":"fixture","usage":{"prompt_tokens":2,"total_tokens":2},"data":[{"object":"embedding","index":1,"embedding":[0.2]},{"object":"embedding","index":0,"embedding":[0.1]}]})");
    int calls{};
    const hermit::public_api::HttpExecutor executor{ [&response, &calls](const auto&)
    {
        ++calls;
        return hermit::public_api::HttpResponseData{ 200, response.dump(), "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor), response.dump());
    response["data"][1]["index"] = 1;
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
    response["data"][1]["index"] = -1;
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
    response["data"][1]["index"] = 2;
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
    EXPECT_EQ(calls, 4);
}

TEST(backend_contract, embedding_response_mutations_are_rejected_without_retry)
{
    for (const auto* backend : { "ollama", "llama-cpp" })
    {
        hermit::Config cfg;
        cfg.llm.backend_name = backend;
        cfg.llm.embedding_target = "/v1/embeddings";
        cfg.llm.model = "fixture";
        cfg.llm.embedding_inputs = { "first", "second" };
        const auto valid = nlohmann::json::parse(R"({"object":"list","model":"fixture","usage":{"prompt_tokens":2,"total_tokens":2},"data":[{"object":"embedding","index":0,"embedding":[0.1]},{"object":"embedding","index":1,"embedding":[0.2]}]})");
        const hermit::public_api::HttpExecutor valid_executor{ [&valid](const auto&)
        {
            return hermit::public_api::HttpResponseData{ 200, valid.dump(), "application/json" };
        } };
        EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, valid_executor), valid.dump());
        std::vector<nlohmann::json> mutations;
        auto missing = valid;
        missing.erase("usage");
        mutations.push_back(missing);
        auto wrong_type = valid;
        wrong_type["data"][0]["embedding"] = "not a vector";
        mutations.push_back(wrong_type);
        auto missing_record = valid;
        missing_record["data"].erase(0);
        mutations.push_back(missing_record);
        auto wrong_metric = valid;
        wrong_metric["usage"]["total_tokens"] = -1;
        mutations.push_back(wrong_metric);
        for (const auto& response : mutations)
        {
            int calls{};
            const hermit::public_api::HttpExecutor executor{ [&response, &calls](const auto&)
            {
                ++calls;
                return hermit::public_api::HttpResponseData{ 200, response.dump(), "application/json" };
            } };
            EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
            EXPECT_EQ(calls, 1);
        }
    }
}

TEST(backend_contract, llama_cpp_embeddings_match_independent_contract)
{
    const auto contracts = LoadBackendContracts();
    const auto& contract{ contracts.at("llama-cpp-embeddings") };
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.llm.model = "fixture-model";
    cfg.llm.embedding_inputs = { "hello", "world" };
    int calls{};
    bool corrupt{};
    const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
    {
        ++calls;
        EXPECT_EQ(request.target, contract.at("target"));
        EXPECT_EQ(nlohmann::json::parse(request.body), contract.at("request"));
        auto response = contract.at("response");
        if (corrupt) response["data"][1]["index"] = 0;
        return hermit::public_api::HttpResponseData{ 200, response.dump(), "application/json" };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::CreateEmbeddings(cfg, executor)), contract.at("response"));
    corrupt = true;
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
    EXPECT_EQ(calls, 2);
}

TEST(backend_contract, base64_embedding_vectors_require_consistent_float32_lengths)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.embedding_target = "/v1/embeddings";
    cfg.llm.model = "fixture";
    cfg.llm.embedding_inputs = { "first", "second" };
    cfg.llm.embedding_options = R"({"encoding_format":"base64","dimensions":1})";
    auto response = nlohmann::json::parse(R"({"object":"list","model":"fixture","usage":{"prompt_tokens":2,"total_tokens":2},"data":[{"object":"embedding","index":0,"embedding":"AAAAAA=="},{"object":"embedding","index":1,"embedding":"AACAPw=="}]})");
    const hermit::public_api::HttpExecutor executor{ [&response](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 200, response.dump(), "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateEmbeddings(cfg, executor), response.dump());
    for (const auto* invalid : { "AAAA", "AAAAAAAAAAA=", "AAAAAAAAAA==", "AAAAAA=A" })
    {
        SCOPED_TRACE(invalid);
        response["data"][1]["embedding"] = invalid;
        EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
    }
    response["data"][1]["embedding"] = "AACAPw==";
    cfg.llm.embedding_options = R"({"encoding_format":"base64","dimensions":2})";
    EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
}

TEST(backend_contract, embedding_dimensions_are_checked_only_for_supported_routes)
{
    for (const auto& [backend, target] : std::vector<std::pair<std::string, std::string>>{
             { "vllm", "/v1/embeddings" }, { "ollama", "/api/embed" } })
    {
        SCOPED_TRACE(backend);
        hermit::Config cfg;
        cfg.llm.backend_name = backend;
        cfg.llm.embedding_target = target;
        cfg.llm.model = "fixture";
        cfg.llm.embedding_inputs = { "first", "second" };
        cfg.llm.embedding_options = R"({"dimensions":2})";
        int calls{};
        bool wrong_dimension{};
        const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
        {
            ++calls;
            EXPECT_EQ(nlohmann::json::parse(request.body).at("dimensions"), 2);
            auto response = backend == "vllm"
                ? nlohmann::json::parse(R"({"object":"list","model":"fixture","usage":{"prompt_tokens":2,"total_tokens":2},"data":[{"object":"embedding","index":0,"embedding":[0.1,0.2]},{"object":"embedding","index":1,"embedding":[0.3,0.4]}]})")
                : nlohmann::json::parse(R"({"model":"fixture","embeddings":[[0.1,0.2],[0.3,0.4]],"total_duration":1,"load_duration":0,"prompt_eval_count":2})");
            if (wrong_dimension)
            {
                if (backend == "vllm") response["data"][1]["embedding"].erase(1);
                else response["embeddings"][1].erase(1);
            }
            return hermit::public_api::HttpResponseData{ 200, response.dump(), "application/json" };
        } };
        EXPECT_FALSE(hermit::llm::CreateEmbeddings(cfg, executor).empty());
        wrong_dimension = true;
        EXPECT_THROW(hermit::llm::CreateEmbeddings(cfg, executor), hermit::CommandLineException);
        EXPECT_EQ(calls, 2);
    }
}

TEST(backend_contract, token_routes_and_fields_match_catalog_and_wire)
{
    using namespace hermit::llm::internal;
    for (const auto& backend : hermit::kTextBackends)
    {
        const auto* contract{ FindTokenContract(backend.name) };
        EXPECT_EQ(contract != nullptr, !backend.tokenize_target.empty()) << backend.name;
    }
    for (const auto& contract : kTokenContracts)
    {
        SCOPED_TRACE(contract.backend);
        const auto* backend = hermit::FindTextBackend(contract.backend);
        ASSERT_NE(backend, nullptr);
        EXPECT_EQ(backend->tokenize_target, contract.tokenize_target);
        EXPECT_EQ(backend->detokenize_target, contract.detokenize_target);
        hermit::Config cfg;
        cfg.llm.backend_name = contract.backend;
        cfg.llm.prompt = "sample";
        cfg.llm.model = "fixture";
        cfg.llm.token_ids = { 1, 2 };
        const auto encode_preview{ BuildTokenizeRequest(cfg) };
        const auto decode_preview{ BuildDetokenizeRequest(cfg) };
        const hermit::public_api::HttpExecutor encode{ [&contract, &encode_preview](const auto& request)
        {
            EXPECT_EQ(request.target, encode_preview.target);
            EXPECT_EQ(request.body, encode_preview.body);
            EXPECT_EQ(request.content_type, encode_preview.content_type);
            EXPECT_EQ(request.target, contract.tokenize_target);
            const auto body = nlohmann::json::parse(request.body);
            EXPECT_EQ(body.at(std::string{ contract.text_field }), "sample");
            EXPECT_EQ(body.contains("model"), contract.send_model);
            if (contract.backend == "koboldcpp") return hermit::public_api::HttpResponseData{ 200, R"({"value":2,"tokens":[1,2]})" };
            if (contract.backend == "vllm") return hermit::public_api::HttpResponseData{ 200, R"({"count":2,"max_model_len":8,"tokens":[1,2]})" };
            if (contract.backend == "llama-cpp") return hermit::public_api::HttpResponseData{ 200, R"({"tokens":[1,2]})" };
            return hermit::public_api::HttpResponseData{ 200, "{}" };
        } };
        EXPECT_FALSE(hermit::llm::Tokenize(cfg, encode).empty());
        const hermit::public_api::HttpExecutor decode{ [&contract, &decode_preview](const auto& request)
        {
            EXPECT_EQ(request.target, decode_preview.target);
            EXPECT_EQ(request.body, decode_preview.body);
            EXPECT_EQ(request.content_type, decode_preview.content_type);
            EXPECT_EQ(request.target, contract.detokenize_target);
            const auto body = nlohmann::json::parse(request.body);
            EXPECT_EQ(body.at(std::string{ contract.tokens_field }), nlohmann::json({ 1, 2 }));
            EXPECT_EQ(body.contains("model"), contract.send_model);
            if (contract.backend == "koboldcpp") return hermit::public_api::HttpResponseData{ 200, R"({"result":"sample","success":true})" };
            if (contract.backend == "vllm") return hermit::public_api::HttpResponseData{ 200, R"({"prompt":"sample"})" };
            if (contract.backend == "llama-cpp") return hermit::public_api::HttpResponseData{ 200, R"({"content":"sample"})" };
            return hermit::public_api::HttpResponseData{ 200, "{}" };
        } };
        EXPECT_FALSE(hermit::llm::Detokenize(cfg, decode).empty());
    }
    EXPECT_EQ(FindTokenContract("ollama"), nullptr);
}

TEST(backend_contract, llamacpp_tokenize_and_detokenize_match_upstream_fixture)
{
    const auto contracts = LoadBackendContracts();
    const auto& contract{ contracts.at("llama-cpp-tokenize") };
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.prompt = "hello";
    cfg.llm.tokenize_options = R"({"add_special":false,"parse_special":true,"with_pieces":false})";
    cfg.llm.token_ids = { 123, 456 };
    int calls{};
    bool decode{};
    const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
    {
        ++calls;
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target, contract.at(decode ? "decode_target" : "target"));
        EXPECT_EQ(nlohmann::json::parse(request.body), contract.at(decode ? "decode_request" : "request"));
        return hermit::public_api::HttpResponseData{ 200,
            contract.at(decode ? "decode_response" : "response").dump(), "application/json" };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::Tokenize(cfg, executor)), contract.at("response"));
    decode = true;
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::Detokenize(cfg, executor)), contract.at("decode_response"));
    EXPECT_EQ(calls, 2);
}

TEST(backend_contract, llamacpp_tokenizer_validates_response_shapes_and_options)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.prompt = "hello";
    const hermit::public_api::HttpExecutor forbidden{ [](const auto&) -> hermit::public_api::HttpResponseData
    {
        ADD_FAILURE() << "Invalid tokenizer options reached transport";
        return {};
    } };
    for (const auto options : { R"({"with_pieces":1})", R"({"add_special":null})", R"({"parse_special":"true"})" })
    {
        cfg.llm.tokenize_options = options;
        EXPECT_THROW(hermit::llm::Tokenize(cfg, forbidden), hermit::CommandLineException);
    }
    cfg.llm.tokenize_options = R"({"with_pieces":true})";
    for (const auto response : { R"({"tokens":[{"id":1,"piece":"a"},{"id":2,"piece":[195,161]}]})",
             R"({"tokens":[{"id":1,"piece":[256]}]})", R"({"tokens":[{"id":-1,"piece":"a"}]})",
             R"({"tokens":[1]})", R"({"tokens":[],"tokens":[]})" })
    {
        const hermit::public_api::HttpExecutor executor{ [response](const auto&)
            { return hermit::public_api::HttpResponseData{ 200, response }; } };
        if (std::string_view{ response }.find("195") != std::string_view::npos)
            EXPECT_FALSE(hermit::llm::Tokenize(cfg, executor).empty());
        else EXPECT_THROW(hermit::llm::Tokenize(cfg, executor), hermit::CommandLineException);
    }
    cfg.llm.tokenize_options.clear();
    for (const auto response : { R"({"tokens":[-1]})", R"({"tokens":[{"id":1,"piece":"a"}]})", R"({})" })
    {
        const hermit::public_api::HttpExecutor executor{ [response](const auto&)
            { return hermit::public_api::HttpResponseData{ 200, response }; } };
        EXPECT_THROW(hermit::llm::Tokenize(cfg, executor), hermit::CommandLineException);
        EXPECT_THROW(hermit::llm::Detokenize(cfg, executor), hermit::CommandLineException);
    }
}

TEST(backend_contract, token_request_builders_validate_before_transport)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "vllm";
    cfg.llm.prompt = "sample";
    cfg.llm.tokenize_options = R"({"messages":[{"role":"user","content":"sample"}]})";
    EXPECT_THROW(hermit::llm::internal::BuildTokenizeRequest(cfg), hermit::CommandLineException);
    cfg.llm.prompt.clear();
    const auto chat{ hermit::llm::internal::BuildTokenizeRequest(cfg) };
    EXPECT_TRUE(nlohmann::json::parse(chat.body).contains("messages"));
    EXPECT_FALSE(nlohmann::json::parse(chat.body).contains("prompt"));
    cfg.llm.token_ids = { 0, -1 };
    EXPECT_THROW(hermit::llm::internal::BuildDetokenizeRequest(cfg), hermit::CommandLineException);
}

TEST(backend_contract, model_actions_classify_side_effects)
{
    using namespace hermit::llm::internal;
    for (const auto& contract : kModelActionContracts)
    {
        SCOPED_TRACE(std::string{ contract.backend } + ":" + std::string{ contract.action });
        EXPECT_EQ(FindModelActionContract(contract.backend, contract.action), &contract);
        if (contract.action == "delete") EXPECT_EQ(contract.effect, OperationEffect::kDelete);
        else if (contract.action == "download-status") EXPECT_EQ(contract.effect, OperationEffect::kRead);
        else EXPECT_EQ(contract.effect, OperationEffect::kChangeState);
    }
    EXPECT_EQ(FindModelActionContract("ollama", "unknown"), nullptr);
}

TEST(backend_contract, chat_media_support_is_backend_specific)
{
    using namespace hermit::llm::internal;
    for (const auto backend : { "llama-cpp", "vllm" })
    {
        EXPECT_TRUE(GetChatMediaContract(backend).audio);
        EXPECT_TRUE(GetChatMediaContract(backend).video);
    }
    for (const auto backend : { "koboldcpp", "ollama" })
    {
        EXPECT_TRUE(GetChatMediaContract(backend).audio);
        EXPECT_FALSE(GetChatMediaContract(backend).video);
    }
    EXPECT_FALSE(GetChatMediaContract("lm-studio").audio);
    EXPECT_FALSE(GetChatMediaContract("unknown").video);
}

TEST(backend_contract, responses_preserve_non_text_output_and_unknown_fields)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_options = R"({"model":"fixture","input":"hello"})";
    const std::string response{ R"({"id":"resp","output":[{"type":"reasoning","summary":[{"text":"thought"}]},{"type":"function_call","name":"lookup","arguments":"{}"},{"type":"message","content":[{"type":"output_audio","data":"UklGRg=="}]}],"usage":{"input_tokens":2,"output_tokens":3,"total_tokens":5},"extension":{"future":true}})" };
    const hermit::public_api::HttpExecutor executor{ [&response](const auto& request)
    {
        EXPECT_EQ(request.target, "/v1/responses");
        return hermit::public_api::HttpResponseData{ 200, response, "application/json" };
    } };
    EXPECT_EQ(hermit::llm::CreateOpenAiResponse(cfg, executor), response);
}

TEST(backend_contract, ollama_generation_omits_unset_options_and_preserves_explicit_zero)
{
    hermit::Config cfg;
    cfg.kc.ollama_compatible = true;
    cfg.kc.model = "fixture";
    const auto original = cfg.kc.GetRequestForCompletions("hello", 8);
    EXPECT_FALSE(original.at("options").contains("temperature"));
    EXPECT_FALSE(original.at("options").contains("num_predict"));
    cfg.kc.common.temperature = 0;
    cfg.kc.common.explicitly_set_fields.insert("temperature");
    cfg.kc.common.max_length_explicit = true;
    const auto explicit_request = cfg.kc.GetRequestForCompletions("hello", 8);
    EXPECT_EQ(explicit_request.at("options").at("temperature"), 0);
    EXPECT_EQ(explicit_request.at("options").at("num_predict"), 8);
    EXPECT_EQ(cfg.kc.GetRequestForCompletions("hello", 8), explicit_request);
    EXPECT_FALSE(original.at("options").contains("temperature"));
}

TEST(backend_contract, text_completion_request_and_response_fixtures)
{
    const auto contracts = LoadBackendContracts();
    for (const std::string& name : { "text-generation-webui", "ollama" })
    {
        const auto& contract{ contracts.at(name) };
        SCOPED_TRACE(name);
        EXPECT_FALSE(contract.at("source").get<std::string>().empty());
        hermit::Config cfg;
        cfg.llm.backend_name = name;
        cfg.llm.completions_target = contract.at("target").get<std::string>();
        cfg.tg.common.model = "fixture-model";
        cfg.kc.model = "fixture-model";
        cfg.kc.ollama_compatible = name == "ollama";
        cfg.tg.openai_compatible = name == "text-generation-webui";
        const auto expected_request = contract.at("request");
        const hermit::public_api::HttpExecutor executor{ [&contract, &expected_request](const auto& request)
        {
            EXPECT_EQ(request.target, contract.at("target"));
            EXPECT_EQ(nlohmann::json::parse(request.body), expected_request);
            return hermit::public_api::HttpResponseData{ 200, contract.at("response").dump(), "application/json" };
        } };
        const auto body = name == "ollama" ? cfg.kc.GetRequestForCompletions("hello", 8)
            : cfg.tg.GetRequestForCompletions("hello", 8);
        EXPECT_EQ(body, expected_request);
        if (name == "text-generation-webui")
            EXPECT_EQ(hermit::llm::SendCompletionsRequest(cfg, "hello", cfg.tg, 8, executor), "world");
        else
        {
            const hermit::public_api::HttpStreamExecutor stream{ [&contract](const auto& request, const auto& handler)
            {
                EXPECT_EQ(request.target, contract.at("target"));
                EXPECT_EQ(nlohmann::json::parse(request.body), contract.at("request"));
                const auto record{ contract.at("response").dump() + "\n" };
                for (const char character : record) EXPECT_TRUE(handler(std::string_view{ &character, 1 }));
                return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson" };
            } };
            EXPECT_EQ(hermit::llm::SendCompletionsRequest(cfg, "hello", cfg.kc, 8, stream), "world");
        }
    }
}

TEST(backend_contract, lmstudio_chat_matches_independent_contract_fixture)
{
    const auto contracts = LoadBackendContracts();
    const auto& contract{ contracts.at("lm-studio-native-chat") };
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"fixture-instance","input":"hello","store":false})";
    int calls{};
    const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
    {
        ++calls;
        EXPECT_EQ(request.target, contract.at("target"));
        EXPECT_EQ(nlohmann::json::parse(request.body), contract.at("request"));
        return hermit::public_api::HttpResponseData{ 200, contract.at("response").dump(), "application/json" };
    } };
    EXPECT_EQ(nlohmann::json::parse(hermit::llm::CreateLmstudioChat(cfg, executor)), contract.at("response"));
    EXPECT_EQ(calls, 1);
}

TEST(backend_contract, lmstudio_chat_rejects_mutated_required_response_fields)
{
    const auto contracts = LoadBackendContracts();
    const auto expected = contracts.at("lm-studio-native-chat").at("response");
    hermit::Config cfg;
    cfg.llm.api_options = R"({"model":"fixture-instance","input":"hello","store":false})";
    for (const std::string mutation : { "missing-instance", "empty-instance", "output-type", "missing-stat",
             "negative-stat", "message-content", "unknown-output" })
    {
        SCOPED_TRACE(mutation);
        auto response = expected;
        if (mutation == "missing-instance") response.erase("model_instance_id");
        else if (mutation == "empty-instance") response["model_instance_id"] = "";
        else if (mutation == "output-type") response["output"] = nullptr;
        else if (mutation == "missing-stat") response["stats"].erase("input_tokens");
        else if (mutation == "negative-stat") response["stats"]["total_output_tokens"] = -1;
        else if (mutation == "message-content") response["output"][0]["content"] = 42;
        else response["output"][0]["type"] = "unknown";
        int calls{};
        const hermit::public_api::HttpExecutor executor{ [&](const auto&)
        {
            ++calls;
            return hermit::public_api::HttpResponseData{ 200, response.dump(), "application/json" };
        } };
        EXPECT_THROW(hermit::llm::CreateLmstudioChat(cfg, executor), hermit::CommandLineException);
        EXPECT_EQ(calls, 1);
    }
}

TEST(backend_contract, image_request_and_binary_response_fixture)
{
    const auto contracts = LoadBackendContracts();
    const auto& contract{ contracts.at("stable-diffusion-webui") };
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.txt2img.target = contract.at("target").get<std::string>();
    const hermit::public_api::HttpExecutor executor{ [&contract](const auto& request)
    {
        EXPECT_EQ(request.target, contract.at("target"));
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("prompt"), contract.at("request").at("prompt"));
        EXPECT_EQ(body.at("negative_prompt"), contract.at("request").at("negative_prompt"));
        return hermit::public_api::HttpResponseData{ 200, contract.at("response").dump(), "application/json" };
    } };
    EXPECT_EQ(hermit::sd::SendRequest(cfg, "blue square", "blur", executor), "image");
}

TEST(backend_contract, voice_request_and_wav_response_fixture)
{
    const auto contracts = LoadBackendContracts();
    const auto& contract{ contracts.at("style-bert-vits2") };
    hermit::Config cfg;
    cfg.sb.target = contract.at("target").get<std::string>();
    const std::string wav{ "RIFF\0\0\0\0WAVE", 12 };
    const hermit::public_api::HttpExecutor executor{ [&contract, &wav](const auto& request)
    {
        EXPECT_EQ(request.method, hermit::public_api::HttpMethod::kPost);
        EXPECT_EQ(request.target.substr(0, request.target.find('?')), contract.at("target"));
        EXPECT_NE(request.target.find("text=hello"), std::string::npos);
        return hermit::public_api::HttpResponseData{ 200, wav, contract.at("response_content_type").get<std::string>(), true };
    } };
    EXPECT_EQ(hermit::sb::SendRequest(cfg, "hello", executor), wav);
}

TEST(backend_contract, image_failure_and_changed_field_are_detectable)
{
    const auto contracts = LoadBackendContracts();
    const auto& contract{ contracts.at("stable-diffusion-webui") };
    hermit::Config cfg;
    cfg.stable_diffusion.mode = hermit::StableDiffusionMode::kTxt2img;
    cfg.stable_diffusion.txt2img.target = contract.at("target").get<std::string>();
    const hermit::public_api::HttpExecutor rejected{ [](const auto&)
    {
        return hermit::public_api::HttpResponseData{ 429, "", "application/json" };
    } };
    EXPECT_THROW(hermit::sd::SendRequest(cfg, "blue square", "blur", rejected), std::exception);
    const hermit::public_api::HttpExecutor changed{ [&contract](const auto& request)
    {
        const auto body = nlohmann::json::parse(request.body);
        EXPECT_EQ(body.at("prompt"), contract.at("request").at("prompt"));
        return hermit::public_api::HttpResponseData{ 200, R"({"images":[]})", "application/json" };
    } };
    EXPECT_THROW(hermit::sd::SendRequest(cfg, "blue square", "blur", changed), std::exception);
}

TEST(backend_contract, semantic_comparison_detects_mutated_request_fields)
{
    const auto contracts = LoadBackendContracts();
    const auto expected = contracts.at("text-generation-webui").at("request");
    auto reordered = nlohmann::json::parse(R"({"stream":false,"prompt":"hello","model":"fixture-model"})");
    EXPECT_EQ(reordered, expected);
    reordered.erase("prompt");
    EXPECT_NE(reordered, expected);
    reordered = expected;
    reordered["stream"] = true;
    EXPECT_NE(reordered, expected);
}

TEST(backend_contract, rejects_incomplete_ollama_stream)
{
    const auto contracts = LoadBackendContracts();
    const auto& contract{ contracts.at("ollama") };
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.completions_target = contract.at("target").get<std::string>();
    cfg.kc.ollama_compatible = true;
    const hermit::public_api::HttpStreamExecutor stream{ [&contract](const auto&, const auto& handler)
    {
        auto record = contract.at("response");
        record["done"] = false;
        EXPECT_TRUE(handler(record.dump() + "\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson" };
    } };
    EXPECT_THROW(hermit::llm::SendCompletionsRequest(cfg, "hello", cfg.kc, 8, stream), std::exception);
}

TEST(backend_contract, stream_transport_failure_propagates_after_partial_data)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.completions_target = "/api/generate";
    cfg.kc.ollama_compatible = true;
    const hermit::public_api::HttpStreamExecutor stream{ [](const auto& request, const auto& handler) -> hermit::public_api::HttpStreamResponseData
    {
        EXPECT_EQ(request.options.request_timeout, std::chrono::seconds{ 7 });
        EXPECT_TRUE(handler(R"({"model":"fixture","created_at":"now","response":"partial","done":false})" "\n"));
        throw std::runtime_error{ "simulated transport timeout" };
    } };
    cfg.timeout_request = 7;
    EXPECT_THROW(hermit::llm::SendCompletionsRequest(cfg, "hello", cfg.kc, 8, stream), std::runtime_error);
}

TEST(backend_contract, ollama_stream_rejects_duplicate_terminal_fields)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.completions_target = "/api/generate";
    cfg.kc.ollama_compatible = true;
    const hermit::public_api::HttpStreamExecutor stream{ [](const auto&, const auto& handler)
    {
        handler(R"({"model":"fixture","created_at":"now","response":"text","done":false,"d\u006fne":true})" "\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson" };
    } };
    EXPECT_THROW(hermit::llm::SendCompletionsRequest(cfg, "hello", cfg.kc, 8, stream), hermit::CommandLineException);
}

TEST(backend_contract, responses_stream_accepts_multiple_events_in_a_large_chunk)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "openai";
    cfg.llm.api_options = R"({"model":"fixture","input":"hello","stream":true})";
    const std::string delta = "data: {\"type\":\"response.output_text.delta\",\"delta\":\""
        + std::string(9U * 1024U * 1024U, 'x') + "\"}\n\n";
    const std::string chunk = delta + delta + "data: {\"type\":\"response.completed\"}\n\n";
    const hermit::public_api::HttpStreamExecutor stream{ [&chunk](const auto&, const auto& handler)
    {
        EXPECT_TRUE(handler(chunk));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    std::size_t forwarded{};
    EXPECT_NO_THROW(hermit::llm::CreateOpenAiResponseStream(cfg, stream,
        [&forwarded](std::string_view bytes) { forwarded += bytes.size(); return true; }));
    EXPECT_EQ(forwarded, chunk.size());
}

TEST(backend_contract, responses_stream_cancellation_does_not_require_a_terminal_event)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "openai";
    cfg.llm.api_options = R"({"model":"fixture","input":"hello","stream":true})";
    const hermit::public_api::HttpStreamExecutor stream{ [](const auto&, const auto& handler)
    {
        EXPECT_FALSE(handler("data: {\"type\":\"response.created\"}\n\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream", true };
    } };
    const auto response = hermit::llm::CreateOpenAiResponseStream(cfg, stream, [](std::string_view) { return false; });
    EXPECT_TRUE(response.stopped_by_handler);
}

TEST(backend_contract, ollama_generate_cancellation_does_not_require_a_terminal_record)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "ollama";
    cfg.llm.api_options = R"({"model":"fixture","prompt":"hello","stream":true})";
    int calls{};
    int delivered{};
    const hermit::public_api::HttpExecutor buffered = [](const auto&) -> hermit::public_api::HttpResponseData
    { throw std::runtime_error{ "Unexpected buffered request" }; };
    const hermit::public_api::HttpStreamExecutor stream = [&](const auto& request, const auto& handler)
    {
        ++calls;
        EXPECT_EQ(request.target, "/api/generate");
        EXPECT_FALSE(handler(R"({"model":"fixture","created_at":"now","response":"hi","done":false})" "\n"));
        return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson", true };
    };
    EXPECT_NO_THROW(hermit::llm::CreateOllamaGenerate(cfg, buffered, stream, [&](std::string_view)
    {
        ++delivered;
        return false;
    }));
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(delivered, 1);
}

TEST(backend_contract, responses_stream_validates_every_split_and_rejects_duplicate_terminal)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_options = R"({"model":"fixture","input":"hello","stream":true})";
    const std::string valid{ "event: response.created\r\ndata: {\"type\":\"response.created\"}\r\n\r\n"
        "event: response.completed\ndata: {\"type\":\"response.completed\"}\n\n" };
    for (std::size_t split{}; split <= valid.size(); ++split)
    {
        SCOPED_TRACE(split);
        const hermit::public_api::HttpStreamExecutor stream{ [&valid, split](const auto&, const auto& handler)
        {
            EXPECT_TRUE(handler(std::string_view{ valid }.substr(0, split)));
            EXPECT_TRUE(handler(std::string_view{ valid }.substr(split)));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        std::string forwarded;
        EXPECT_NO_THROW(hermit::llm::CreateOpenAiResponseStream(cfg, stream,
            [&forwarded](std::string_view chunk) { forwarded.append(chunk); return true; }));
        EXPECT_EQ(forwarded, valid);
    }
    const hermit::public_api::HttpStreamExecutor duplicate{ [&valid](const auto&, const auto& handler)
    {
        handler(valid);
        handler("data: {\"type\":\"response.completed\"}\n\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::CreateOpenAiResponseStream(cfg, duplicate,
        [](std::string_view) { return true; }), hermit::CommandLineException);
    const hermit::public_api::HttpStreamExecutor duplicate_key{ [](const auto&, const auto& handler)
    {
        handler("data: {\"type\":\"response.created\",\"ty\\u0070e\":\"response.completed\"}\n\n");
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::CreateOpenAiResponseStream(cfg, duplicate_key,
        [](std::string_view) { return true; }), hermit::CommandLineException);
}

TEST(backend_contract, responses_stream_preserves_utf8_across_every_byte_boundary)
{
    hermit::Config cfg;
    cfg.llm.backend_name = "llama-cpp";
    cfg.llm.api_options = R"({"model":"fixture","input":"hello","stream":true})";
    const std::string text{ "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E e\xCC\x81 \xF0\x9F\x98\x80\r\n" };
    const std::string event{ "data: " + nlohmann::json{ { "type", "response.output_text.delta" },
        { "delta", text } }.dump() + "\n\ndata: {\"type\":\"response.completed\"}\n\n" };
    for (std::size_t split{}; split <= event.size(); ++split)
    {
        SCOPED_TRACE(split);
        const hermit::public_api::HttpStreamExecutor executor{ [&event, split](const auto&, const auto& handler)
        {
            EXPECT_TRUE(handler(std::string_view{ event }.substr(0, split)));
            EXPECT_TRUE(handler(std::string_view{ event }.substr(split)));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
        } };
        std::string forwarded;
        EXPECT_NO_THROW(hermit::llm::CreateOpenAiResponseStream(cfg, executor,
            [&forwarded](std::string_view chunk) { forwarded.append(chunk); return true; }));
        EXPECT_EQ(forwarded, event);
    }
    const std::string invalid{ "data: {\"type\":\"response.output_text.delta\",\"delta\":\"\xFF\"}\n\n" };
    const hermit::public_api::HttpStreamExecutor malformed{ [&invalid](const auto&, const auto& handler)
    {
        handler(invalid);
        return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream" };
    } };
    EXPECT_THROW(hermit::llm::CreateOpenAiResponseStream(cfg, malformed,
        [](std::string_view) { return true; }), hermit::CommandLineException);
}

TEST(backend_contract, parallel_native_ollama_stream_fragments_are_isolated)
{
    std::promise<void> first_started;
    std::promise<void> second_started;
    auto first_ready = first_started.get_future();
    auto second_ready = second_started.get_future();
    const auto run = [](const char* model, const hermit::public_api::HttpStreamExecutor& executor)
    {
        hermit::Config cfg;
        cfg.llm.backend_name = "ollama";
        cfg.llm.completions_target = "/api/generate";
        cfg.kc.ollama_compatible = true;
        cfg.kc.model = model;
        return hermit::llm::SendCompletionsRequest(cfg, "hello", cfg.kc, 8, executor);
    };
    auto first = std::async(std::launch::async, [&]
    {
        const hermit::public_api::HttpStreamExecutor executor{ [&](const auto& request, const auto& handler)
        {
            EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "first");
            first_started.set_value();
            if (second_ready.wait_for(std::chrono::seconds{ 10 }) != std::future_status::ready)
                throw std::runtime_error{ "stream synchronization timed out" };
            EXPECT_TRUE(handler(R"({"model":"first","created_at":"now","response":"one","done":false})" "\n"));
            EXPECT_TRUE(handler(R"({"model":"first","created_at":"now","response":"!","done":true})" "\n"));
            return hermit::public_api::HttpStreamResponseData{ 200, "application/x-ndjson" };
        } };
        return run("first", executor);
    });
    auto second = std::async(std::launch::async, [&]
    {
        const hermit::public_api::HttpStreamExecutor executor{ [&](const auto& request, const auto& handler)
        {
            EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "second");
            second_started.set_value();
            if (first_ready.wait_for(std::chrono::seconds{ 10 }) != std::future_status::ready)
                throw std::runtime_error{ "stream synchronization timed out" };
            EXPECT_TRUE(handler(R"({"model":"second","created_at":"now","response":"two","done":false})" "\n"));
            throw std::runtime_error{ "simulated transport failure" };
            return hermit::public_api::HttpStreamResponseData{};
        } };
        return run("second", executor);
    });
    EXPECT_EQ(first.get(), "one!");
    EXPECT_THROW(second.get(), std::runtime_error);
}

TEST(backend_contract, parallel_stream_cancellation_and_failure_are_isolated)
{
    std::promise<void> first_started;
    std::promise<void> second_started;
    auto first_ready = first_started.get_future();
    auto second_ready = second_started.get_future();
    const auto run = [](const char* model, const hermit::public_api::HttpStreamExecutor& executor,
        const hermit::public_api::HttpStreamHandler& handler)
    {
        hermit::Config cfg;
        cfg.llm.backend_name = "llama-cpp";
        cfg.llm.api_options = nlohmann::json{ { "model", model }, { "input", "hello" }, { "stream", true } }.dump();
        return hermit::llm::CreateOpenAiResponseStream(cfg, executor, handler);
    };
    auto cancelled = std::async(std::launch::async, [&]
    {
        const hermit::public_api::HttpStreamExecutor executor{ [&](const auto& request, const auto& handler)
        {
            EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "first");
            first_started.set_value();
            if (second_ready.wait_for(std::chrono::seconds{ 10 }) != std::future_status::ready)
                throw std::runtime_error{ "stream synchronization timed out" };
            EXPECT_FALSE(handler("data: {\"type\":\"response.created\"}\n\n"));
            return hermit::public_api::HttpStreamResponseData{ 200, "text/event-stream", true };
        } };
        return run("first", executor, [](std::string_view) { return false; });
    });
    auto failed = std::async(std::launch::async, [&]
    {
        const hermit::public_api::HttpStreamExecutor executor{ [&](const auto& request, const auto& handler)
            -> hermit::public_api::HttpStreamResponseData
        {
            EXPECT_EQ(nlohmann::json::parse(request.body).at("model"), "second");
            second_started.set_value();
            if (first_ready.wait_for(std::chrono::seconds{ 10 }) != std::future_status::ready)
                throw std::runtime_error{ "stream synchronization timed out" };
            EXPECT_TRUE(handler("data: {\"type\":\"response.created\"}\n\n"));
            throw std::runtime_error{ "simulated transport failure" };
        } };
        return run("second", executor, [](std::string_view) { return true; });
    });
    EXPECT_TRUE(cancelled.get().stopped_by_handler);
    EXPECT_THROW(failed.get(), std::runtime_error);
}
