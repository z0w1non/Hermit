#include <string>

#include <boost/nowide/iostream.hpp>

#include "command_line_backend_api_internal.hpp"
#include "config.hpp"

namespace hermit::command_line::internal
{
    ParseResult ConfigureBackendApiCommand(const std::string& action, Config& cfg,
        const std::string& backend_name, bool backend_option_present,
        bool backend_host_defaulted, bool backend_port_defaulted)
    {
        if (backend_option_present) cfg.llm.backend_name = backend_name;
        if ((action != "request" && action != "stream" && action != "handshake" && action != "websocket" && action != "mcp") || (cfg.llm.backend_name != "text-generation-webui" && cfg.llm.backend_name != "koboldcpp"
            && cfg.llm.backend_name != "style-bert-vits2"
            && cfg.llm.backend_name != "lm-studio" && cfg.llm.backend_name != "llama-cpp"
            && cfg.llm.backend_name != "vllm" && cfg.llm.backend_name != "ollama"))
        {
            boost::nowide::cerr << "backend-api <request|stream|handshake|websocket|mcp> は text-generation-webui/koboldcpp/style-bert-vits2/lm-studio/llama-cpp/vllm/ollama に対応します。mcp は koboldcpp 専用です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "mcp")
        {
            if (cfg.llm.backend_name != "koboldcpp" || cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty())
            {
                boost::nowide::cerr << "backend-api mcp は --backend koboldcpp と JSON の --request-json が必要です。method/path は POST /mcp 固定です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.api_method = "POST";
            cfg.llm.api_path = "/mcp";
            cfg.llm.api_content_type = "application/json";
        }
        const std::string& method{ cfg.llm.api_method };
        if (method != "GET" && method != "POST" && method != "PUT" && method != "PATCH"
            && method != "DELETE" && method != "HEAD" && method != "OPTIONS")
        {
            boost::nowide::cerr << "backend-api request の --http-method は GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS のいずれかです。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (cfg.llm.api_path.empty() || cfg.llm.api_path.front() != '/')
        {
            boost::nowide::cerr << "backend-api request には '/' から始まる --http-path が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (!cfg.llm.api_options.empty() && !cfg.llm.api_body_file.empty())
        {
            boost::nowide::cerr << "--request-json と --request-body-file は併用できません。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "handshake" && (method != "GET" || !cfg.llm.api_options.empty()
            || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()))
        {
            boost::nowide::cerr << "backend-api handshake は GET 専用で request body と Content-Type を指定できません。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "websocket" && (method != "GET" || !cfg.llm.api_options.empty()
            || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()))
        {
            boost::nowide::cerr << "backend-api websocket は GET 専用で HTTP request body と Content-Type を指定できません。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (action == "websocket" && cfg.llm.api_websocket_receive_count <= 0)
        {
            boost::nowide::cerr << "backend-api websocket には正の --websocket-receive-count が必要です。\n";
            return ParseResult::kProgramOptionsError;
        }
        if (cfg.llm.backend_name == "style-bert-vits2")
        {
            if (backend_host_defaulted) cfg.backend_connection.host = cfg.sb.host;
            if (backend_port_defaulted) cfg.backend_connection.port = cfg.sb.port;
        }
        else if (cfg.llm.backend_name == "lm-studio") cfg.backend_connection.port = backend_port_defaulted ? "1234" : cfg.backend_connection.port;
        else if (cfg.llm.backend_name == "llama-cpp") cfg.backend_connection.port = backend_port_defaulted ? "9931" : cfg.backend_connection.port;
        else if (cfg.llm.backend_name == "vllm") cfg.backend_connection.port = backend_port_defaulted ? "8000" : cfg.backend_connection.port;
        else if (cfg.llm.backend_name == "ollama") cfg.backend_connection.port = backend_port_defaulted ? "11434" : cfg.backend_connection.port;
        else if (cfg.llm.backend_name == "koboldcpp") cfg.backend_connection.port = backend_port_defaulted ? "5001" : cfg.backend_connection.port;
        cfg.command_mode = action == "mcp" ? CommandMode::kCallKcMcp
            : action == "stream" ? CommandMode::kStreamLlmApi
            : action == "handshake" ? CommandMode::kLlmApiWebSocketHandshake
            : action == "websocket" ? CommandMode::kLlmApiWebSocket : CommandMode::kRequestLlmApi;

        return ParseResult::kSuccess;
    }
}
