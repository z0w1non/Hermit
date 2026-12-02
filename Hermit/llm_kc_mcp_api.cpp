#include <filesystem>
#include <ios>
#include <stdexcept>
#include <string>
#include <string_view>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_adapter.hpp"

namespace hermit::llm
{
    namespace
    {
        using Json = nlohmann::json;

        Json ParseKcMcpRequest(std::string_view body)
        {
            Json request{ Json::parse(body) };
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
            const Json empty_params{ Json::object() };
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
            const Json response{ Json::parse(body) };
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
        const Json mcp_request{ ParseKcMcpRequest(request.body) };
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        ValidateKcMcpResponse(response.body, mcp_request);
        return response;
    }
}
