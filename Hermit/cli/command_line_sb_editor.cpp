#include <string>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options.hpp>
#include <nlohmann/json.hpp>

#include "command_line_sb_editor_internal.hpp"
#include "config.hpp"
#include "filesystem.hpp"

namespace hermit::command_line::internal
{
    bool ConfigureStyleBertVits2EditorVersion(Config& cfg, const boost::program_options::variables_map& vm)
    {
        if ((cfg.llm.api_path != "/" && cfg.llm.api_path != "/api/version")
            || (cfg.llm.api_method != "GET" && cfg.llm.api_method != "POST")
            || !cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty())
        {
            boost::nowide::cerr << "editor version は GET /api/version 専用です。API method、path、request body は指定できません。\n";
            return false;
        }

        cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
        cfg.llm.api_method = "GET";
        cfg.llm.api_path = "/api/version";
        cfg.command_mode = CommandMode::kRequestLlmApi;
        return true;
    }

    bool ConfigureStyleBertVits2EditorTextOperation(const std::string& action, Config& cfg,
        const boost::program_options::variables_map& vm)
    {
        const bool is_g2p{ action == "g2p" };
        if (!is_g2p && action != "normalize")
        {
            boost::nowide::cerr << "editor は g2p または normalize を指定してください。\n";
            return false;
        }

        const std::string path{ is_g2p ? "/api/g2p" : "/api/normalize" };
        if ((cfg.llm.api_path != "/" && cfg.llm.api_path != path)
            || (cfg.llm.api_method != "GET" && cfg.llm.api_method != "POST")
            || !cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty())
        {
            boost::nowide::cerr << "editor " << action << " は POST " << path
                << " 専用です。API path、JSON options、request body file は指定できません。\n";
            return false;
        }

        const std::string text{ filesystem::PromptFromStringOrFilePath(
            cfg.llm.prompt, cfg.llm.prompt_file, cfg) };
        if (text.empty())
        {
            boost::nowide::cerr << "editor " << action << " には空でない --prompt または --prompt-file が必要です。\n";
            return false;
        }

        cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
        cfg.llm.api_method = "POST";
        cfg.llm.api_path = path;
        cfg.llm.api_options = nlohmann::json{ { "text", text } }.dump();
        cfg.llm.api_content_type = "application/json";
        cfg.command_mode = CommandMode::kRequestLlmApi;
        return true;
    }

    bool ConfigureStyleBertVits2EditorSynthesis(const std::string& action, Config& cfg,
        const boost::program_options::variables_map& vm)
    {
        const bool is_synthesis{ action == "synthesis" };
        if (!is_synthesis && action != "multi-synthesis")
        {
            boost::nowide::cerr << "editor は synthesis または multi-synthesis を指定してください。\n";
            return false;
        }

        const std::string path{ is_synthesis ? "/api/synthesis" : "/api/multi_synthesis" };
        if ((cfg.llm.api_path != "/" && cfg.llm.api_path != path)
            || (cfg.llm.api_method != "GET" && cfg.llm.api_method != "POST")
            || cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty())
        {
            boost::nowide::cerr << "editor " << action << " には JSON request を表す --request-json が必要です。"
                << " route/method は固定で、raw request body file は指定できません。\n";
            return false;
        }

        cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
        cfg.llm.api_method = "POST";
        cfg.llm.api_path = path;
        cfg.llm.api_content_type = "application/json";
        cfg.command_mode = CommandMode::kCreateSbEditorSynthesis;
        return true;
    }

    bool ConfigureStyleBertVits2EditorDictionary(const std::string& action, Config& cfg,
        const boost::program_options::variables_map& vm)
    {
        const bool is_list{ action == "dictionary-list" };
        const bool is_add{ action == "dictionary-add" };
        const bool is_update{ action == "dictionary-update" };
        const bool is_delete{ action == "dictionary-delete" };
        if (!is_list && !is_add && !is_update && !is_delete)
        {
            boost::nowide::cerr << "editor は dictionary-list/add/update/delete を指定してください。\n";
            return false;
        }

        const bool requires_word_id{ is_update || is_delete };
        const bool requires_body{ is_add || is_update };
        if (requires_word_id != !cfg.sb.editor_word_id.empty()
            || requires_body != !cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty()
            || (cfg.llm.api_method != "GET" && cfg.llm.api_method != "POST"
                && cfg.llm.api_method != "PUT" && cfg.llm.api_method != "DELETE"))
        {
            boost::nowide::cerr << "editor " << action << " は操作に応じて --style-bert-vits2-editor-word-id と"
                << " --request-json を指定します。raw request body file は使用できません。\n";
            return false;
        }

        const std::string path{ is_list ? "/api/user_dict"
            : requires_word_id ? "/api/user_dict_word/" + cfg.sb.editor_word_id : "/api/user_dict_word" };
        if (cfg.llm.api_path != "/" && cfg.llm.api_path != path)
        {
            boost::nowide::cerr << "editor " << action << " の API path は操作から決まります。\n";
            return false;
        }

        cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
        cfg.llm.api_method = is_list ? "GET" : is_add ? "POST" : is_update ? "PUT" : "DELETE";
        cfg.llm.api_path = path;
        if (requires_body) cfg.llm.api_content_type = "application/json";
        cfg.command_mode = CommandMode::kRequestLlmApi;
        return true;
    }
}
