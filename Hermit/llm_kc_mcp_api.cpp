#include <algorithm>
#include <chrono>
#include <filesystem>
#include <ios>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "generation_json_internal.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"

namespace hermit::llm
{
    namespace
    {
        using Json = nlohmann::json;

        Json ParseKcMcpRequest(std::string_view body)
        {
            Json request = Json::parse(body);
            const auto invalid_request = []
            {
                throw std::invalid_argument{ "KoboldCpp MCP request must be a JSON-RPC 2.0 request for initialize, tools/list, or tools/call" };
            };
            if (!request.is_object() || !request.contains("jsonrpc") || request.at("jsonrpc") != "2.0"
                || !request.contains("id") || (!request.at("id").is_string() && !request.at("id").is_number_integer())
                || !request.contains("method") || !request.at("method").is_string()
                || (request.contains("params") && !request.at("params").is_object()))
            {
                invalid_request();
            }

            const std::string& method{ request.at("method").get_ref<const std::string&>() };
            if (method != "tools/list" && !request.contains("params")) invalid_request();
            const Json empty_params = Json::object();
            const Json& params{ request.contains("params") ? request.at("params") : empty_params };
            if (method == "initialize")
            {
                if (!params.contains("protocolVersion") || !params.at("protocolVersion").is_string()
                    || !params.contains("capabilities") || !params.at("capabilities").is_object()
                    || !params.contains("clientInfo") || !params.at("clientInfo").is_object()
                    || !params.at("clientInfo").contains("name") || !params.at("clientInfo").at("name").is_string()
                    || !params.at("clientInfo").contains("version") || !params.at("clientInfo").at("version").is_string())
                {
                    invalid_request();
                }
            }
            else if (method == "tools/list")
            {
                if (params.contains("cursor") && !params.at("cursor").is_string()) invalid_request();
            }
            else if (method == "tools/call")
            {
                if (!params.contains("name") || !params.at("name").is_string()
                    || (params.contains("arguments") && !params.at("arguments").is_object()))
                {
                    invalid_request();
                }
            }
            else
            {
                invalid_request();
            }
            return request;
        }

        void ValidateKcMcpResponse(std::string_view body, const Json& request)
        {
            const Json response = Json::parse(body);
            const auto invalid_response = []
            {
                throw std::invalid_argument{ "KoboldCpp MCP response must match the JSON-RPC 2.0 method contract" };
            };
            if (!response.is_object() || !response.contains("jsonrpc") || response.at("jsonrpc") != "2.0"
                || !response.contains("id") || (!response.at("id").is_string() && !response.at("id").is_number_integer())
                || response.at("id") != request.at("id")
                || (response.contains("result") == response.contains("error")))
            {
                invalid_response();
            }
            if (response.contains("error"))
            {
                const Json& error{ response.at("error") };
                if (!error.is_object() || !error.contains("code") || !error.at("code").is_number_integer()
                    || !error.contains("message") || !error.at("message").is_string())
                {
                    invalid_response();
                }
                return;
            }

            const Json& result{ response.at("result") };
            const std::string& method{ request.at("method").get_ref<const std::string&>() };
            if (!result.is_object()) invalid_response();
            if (method == "initialize")
            {
                if (!result.contains("protocolVersion") || !result.at("protocolVersion").is_string()
                    || !result.contains("capabilities") || !result.at("capabilities").is_object()
                    || !result.contains("serverInfo") || !result.at("serverInfo").is_object()
                    || !result.at("serverInfo").contains("name") || !result.at("serverInfo").at("name").is_string()
                    || !result.at("serverInfo").contains("version") || !result.at("serverInfo").at("version").is_string())
                {
                    invalid_response();
                }
            }
            else if (method == "tools/list")
            {
                if (!result.contains("tools") || !result.at("tools").is_array()
                    || (result.contains("nextCursor") && !result.at("nextCursor").is_string()))
                {
                    invalid_response();
                }
                for (const Json& tool : result.at("tools"))
                {
                    if (!tool.is_object() || !tool.contains("name") || !tool.at("name").is_string()
                        || !tool.contains("inputSchema") || !tool.at("inputSchema").is_object())
                    {
                        invalid_response();
                    }
                }
            }
            else if (method == "tools/call")
            {
                if (!result.contains("content") || !result.at("content").is_array()
                    || (result.contains("isError") && !result.at("isError").is_boolean()))
                {
                    invalid_response();
                }
                for (const Json& item : result.at("content"))
                {
                    if (!item.is_object() || !item.contains("type") || !item.at("type").is_string())
                        invalid_response();
                }
            }
            else
            {
                invalid_response();
            }
        }
    }

    public_api::HttpResponseData CallKcMcp(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        const public_api::HttpRequestData request{ internal::BuildApiRequestData(cfg,
            [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            }) };
        const Json mcp_request = ParseKcMcpRequest(request.body);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        ValidateKcMcpResponse(response.body, mcp_request);
        return response;
    }

    std::string SearchKcWeb(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (cfg.llm.web_query.empty())
            throw std::invalid_argument{ "web search requires --query" };
        public_api::HttpTransportOptions options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
        const Json body{ { "q", cfg.llm.web_query } };
        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, "/api/extra/websearch", body.dump(), std::move(options)) };
        internal::AddApiHeaders(cfg, request);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        const Json results = internal::ParseResponseJson(response.body);
        if (!results.is_array() || !std::all_of(results.begin(), results.end(), [](const Json& result)
            {
                if (!result.is_object()) return false;
                for (const char* field : { "title", "url", "desc", "content" })
                    if (!result.contains(field) || !result.at(field).is_string()) return false;
                return true;
            }))
            hermit::ThrowBackendResponse("Invalid KoboldCpp web search response");
        return response.body;
    }

    std::string ManageKcServerFeature(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        const std::string& path{ cfg.llm.api_path };
        const bool is_shared_story{ path.starts_with("/api/extra/multiplayer/") };
        const bool is_server_save{ path.starts_with("/api/extra/data/") };
        const bool is_server_shutdown{ path == "/api/extra/shutdown" };
        if (cfg.llm.backend_name != "koboldcpp" || cfg.llm.api_method != "POST"
            || (!is_shared_story && !is_server_save && !is_server_shutdown))
            throw std::invalid_argument{ "KoboldCpp server feature requires a supported POST route" };

        const std::string& action{ cfg.llm.model_action };
        public_api::HttpRequestData request{ internal::BuildApiRequestData(cfg,
            [](const std::filesystem::path& file, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(file, mode);
            }) };
        if (action == "server-shutdown") request.options.authorization.reset();
        const auto invalid_request = []
        {
            throw std::invalid_argument{ "KoboldCpp server feature request does not match the route schema" };
        };
        Json body = Json::object();
        if (!request.body.empty())
        {
            body = Json::parse(request.body);
            if (!body.is_object()) invalid_request();
        }
        if (action == "shared-story-status")
        {
            if (path != "/api/extra/multiplayer/status") invalid_request();
            if (body.contains("sender") && !body.at("sender").is_string()) invalid_request();
            if (body.contains("senderbusy") && !body.at("senderbusy").is_boolean()) invalid_request();
        }
        else if (action == "shared-story-get")
        {
            if (path != "/api/extra/multiplayer/getstory" || !request.body.empty()) invalid_request();
        }
        else if (action == "shared-story-set")
        {
            if (path != "/api/extra/multiplayer/setstory" || !body.contains("full_update") || !body.at("full_update").is_boolean()
                || !body.contains("sender") || !body.at("sender").is_string()
                || !body.contains("data_format") || !body.at("data_format").is_string()
                || !body.contains("data") || !body.at("data").is_string()) invalid_request();
        }
        else if (action == "server-saves-list")
        {
            if (path != "/api/extra/data/list" || !request.body.empty()) invalid_request();
        }
        else if (action == "server-saves-load")
        {
            if (path != "/api/extra/data/load" || !body.contains("slot") || !body.at("slot").is_string()) invalid_request();
        }
        else if (action == "server-saves-save")
        {
            if (path != "/api/extra/data/save" || !body.contains("slot") || !body.at("slot").is_string()
                || !body.contains("format") || !body.at("format").is_string()
                || !body.contains("title") || !body.at("title").is_string()
                || !body.contains("data") || !body.at("data").is_string()) invalid_request();
        }
        else if (action == "server-shutdown")
        {
            if (!is_server_shutdown || !request.body.empty()) invalid_request();
        }
        else invalid_request();

        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (action == "shared-story-get")
        {
            // KoboldCpp 1.127 labels the raw base64 story as application/json.
            if (!response.content_type.starts_with("text/plain") && !response.content_type.starts_with("application/json"))
                throw std::invalid_argument{ "KoboldCpp multiplayer story response must be text/plain or application/json" };
            return response.body;
        }

        const Json result = Json::parse(response.body);
        if (action == "server-saves-list")
        {
            if (!result.is_array() || !std::all_of(result.begin(), result.end(), [](const Json& item) { return item.is_string(); }))
                throw std::invalid_argument{ "KoboldCpp server save list response must be a string array" };
        }
        else if (action == "shared-story-status")
        {
            if (!result.is_object() || !result.contains("turn_major") || !result.at("turn_major").is_number_integer()
                || !result.contains("turn_minor") || !result.at("turn_minor").is_number_integer()
                || !result.contains("idle") || !result.at("idle").is_boolean()
                || !result.contains("data_format") || !result.at("data_format").is_string())
                throw std::invalid_argument{ "KoboldCpp multiplayer status response does not match its documented schema" };
        }
        else if (action == "shared-story-set")
        {
            if (!result.is_object() || !result.contains("success") || !result.at("success").is_boolean()
                || !result.contains("turn_major") || !result.at("turn_major").is_number_integer()
                || !result.contains("turn_minor") || !result.at("turn_minor").is_number_integer()
                || !result.contains("idle") || !result.at("idle").is_boolean()
                || !result.contains("data_format") || !result.at("data_format").is_string())
                throw std::invalid_argument{ "KoboldCpp multiplayer story update response does not match its documented schema" };
        }
        else if (action == "server-saves-load")
        {
            if (!result.is_object() || !result.contains("success") || !result.at("success").is_boolean()
                || !result.contains("data") || (!result.at("data").is_null() && (!result.at("data").is_object()
                    || !result.at("data").contains("title") || !result.at("data").at("title").is_string()
                    || !result.at("data").contains("format") || !result.at("data").at("format").is_string()
                    || !result.at("data").contains("data") || !result.at("data").at("data").is_string())))
                throw std::invalid_argument{ "KoboldCpp server save load response does not match its documented schema" };
        }
        else if (!result.is_object() || !result.contains("success") || !result.at("success").is_boolean()
            || (result.contains("error") && !result.at("error").is_string()))
            throw std::invalid_argument{ "KoboldCpp server save response does not match its documented schema" };

        if (result.contains("success") && !result.at("success").get<bool>())
            hermit::ThrowException(RuntimeException{} << error_info::Description{
                "KoboldCpp server feature operation failed" });
        return response.body;
    }
}
