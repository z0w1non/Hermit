#include <algorithm>
#include <string>
#include <string_view>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options.hpp>

#include "command_line_ollama_service_internal.hpp"
#include "config.hpp"

namespace hermit::command_line::internal
{
    ParseResult ConfigureOllamaServiceCommand(std::string_view command, std::string_view action,
        Config& cfg, const boost::program_options::variables_map& vm)
    {
        if (command == "usage" || command == "balance")
        {
            const auto backend_iterator{ vm.find("backend") };
            if (action != "show" || backend_iterator == vm.end()
                || backend_iterator->second.as<std::string>() != "ollama")
            {
                boost::nowide::cerr << command << " show は --backend ollama が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (command == "usage")
            {
                if ((cfg.llm.ollama_usage_range != "24h" && cfg.llm.ollama_usage_range != "7d"
                    && cfg.llm.ollama_usage_range != "30d")
                    || (cfg.llm.ollama_usage_scope != "self" && cfg.llm.ollama_usage_scope != "team")
                    || (!cfg.llm.ollama_usage_group_by.empty() && cfg.llm.ollama_usage_group_by != "model"))
                {
                    boost::nowide::cerr << "Ollama usage の range/scope/group-by が無効です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.command_mode = CommandMode::kGetOllamaUsage;
            }
            else
            {
                if (!vm.at("ollama-usage-range").defaulted() || !vm.at("ollama-usage-scope").defaulted()
                    || !vm.at("ollama-usage-group-by").defaulted())
                {
                    boost::nowide::cerr << "Ollama usage 用 options は balance show では使用できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.command_mode = CommandMode::kGetOllamaBalance;
            }
            cfg.llm.backend_name = "ollama";
            if (cfg.llm.api_key.empty())
            {
                boost::nowide::cerr << command << " show には --llm-api-key が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (vm.at("llm-host").defaulted()) cfg.llm.host = "https://ollama.com";
            if (!cfg.llm.host.starts_with("https://"))
            {
                boost::nowide::cerr << command << " show には https:// を含む --llm-host が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.port = vm.at("llm-port").defaulted() ? "443" : cfg.llm.port;
            return ParseResult::kSuccess;
        }
        if (command == "cloud")
        {
            const auto backend_iterator{ vm.find("backend") };
            if (action != "status" || backend_iterator == vm.end()
                || backend_iterator->second.as<std::string>() != "ollama")
            {
                boost::nowide::cerr << "cloud status は --backend ollama が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "ollama";
            cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
            cfg.command_mode = CommandMode::kGetOllamaCloudStatus;
            return ParseResult::kSuccess;
        }
        if (command == "account")
        {
            const auto backend_iterator{ vm.find("backend") };
            if ((action != "show" && action != "signout") || backend_iterator == vm.end()
                || backend_iterator->second.as<std::string>() != "ollama")
            {
                boost::nowide::cerr << "account show|signout は --backend ollama が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "ollama";
            cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
            cfg.command_mode = action == "show" ? CommandMode::kGetOllamaAccount : CommandMode::kSignoutOllamaAccount;
            return ParseResult::kSuccess;
        }
        if (command == "blobs")
        {
            const auto backend_iterator{ vm.find("backend") };
            const std::string& digest{ cfg.llm.ollama_blob_digest };
            const bool valid_digest{ digest.size() == 71 && digest.substr(0, 7) == "sha256:"
                && std::all_of(digest.begin() + 7, digest.end(), [](char character)
                {
                    return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
                }) };
            if ((action != "exists" && action != "create") || backend_iterator == vm.end()
                || backend_iterator->second.as<std::string>() != "ollama" || !valid_digest
                || !cfg.llm.api_options.empty() || !cfg.llm.api_content_type.empty()
                || (action == "exists" && !cfg.llm.api_body_file.empty())
                || (action == "create" && cfg.llm.api_body_file.empty()))
            {
                boost::nowide::cerr << "blobs exists|create は Ollama と digest を必要とし、create には --llm-api-body-file が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "ollama";
            cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
            cfg.command_mode = action == "exists" ? CommandMode::kCheckOllamaBlob : CommandMode::kCreateOllamaBlob;
            return ParseResult::kSuccess;
        }
        if (command == "web")
        {
            const auto backend_iterator{ vm.find("backend") };
            if ((action != "search" && action != "fetch") || backend_iterator == vm.end()
                || backend_iterator->second.as<std::string>() != "ollama")
            {
                boost::nowide::cerr << "web search|fetch requires --backend ollama.\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.ollama_web_target != "hosted" && cfg.llm.ollama_web_target != "local")
            {
                boost::nowide::cerr << "--ollama-web-target must be hosted or local.\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "search")
            {
                if (cfg.llm.ollama_web_query.empty() || cfg.llm.ollama_web_max_results < 1
                    || cfg.llm.ollama_web_max_results > 10 || !vm.at("ollama-web-url").defaulted())
                {
                    boost::nowide::cerr << "web search requires a query, max-results from 1 to 10, and no URL.\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.command_mode = CommandMode::kSearchOllamaWeb;
            }
            else
            {
                if (cfg.llm.ollama_web_url.empty() || !vm.at("ollama-web-query").defaulted()
                    || !vm.at("ollama-web-max-results").defaulted())
                {
                    boost::nowide::cerr << "web fetch requires a URL and does not accept search options.\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.command_mode = CommandMode::kFetchOllamaWeb;
            }
            if (cfg.llm.ollama_web_target == "hosted" && cfg.llm.api_key.empty())
            {
                boost::nowide::cerr << "Ollama hosted web APIs require --llm-api-key.\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "ollama";
            if (cfg.llm.ollama_web_target == "hosted")
            {
                if (vm.at("llm-host").defaulted()) cfg.llm.host = "https://ollama.com";
                if (!cfg.llm.host.starts_with("https://"))
                {
                    boost::nowide::cerr << "Ollama hosted web APIs require an https:// --llm-host.\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.port = vm.at("llm-port").defaulted() ? "443" : cfg.llm.port;
            }
            else
            {
                if (vm.at("llm-host").defaulted()) cfg.llm.host = "http://localhost";
                cfg.llm.port = vm.at("llm-port").defaulted() ? "11434" : cfg.llm.port;
            }
            return ParseResult::kSuccess;
        }

        return ParseResult::kProgramOptionsError;
    }
}
