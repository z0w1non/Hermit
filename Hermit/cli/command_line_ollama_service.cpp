#include <algorithm>
#include <string>
#include <string_view>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options.hpp>

#include "command_line_ollama_service_internal.hpp"
#include "config.hpp"
#include "http.hpp"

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
                if ((cfg.ollama.usage_range != "24h" && cfg.ollama.usage_range != "7d"
                    && cfg.ollama.usage_range != "30d")
                    || (cfg.ollama.usage_scope != "self" && cfg.ollama.usage_scope != "team")
                    || (!cfg.ollama.usage_group_by.empty() && cfg.ollama.usage_group_by != "model"))
                {
                    boost::nowide::cerr << "Ollama usage の range/scope/group-by が無効です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.command_mode = CommandMode::kGetOllamaUsage;
            }
            else
            {
                const auto option_was_set{ [&vm](const char* name)
                {
                    const auto option{ vm.find(name) };
                    return option != vm.end() && !option->second.defaulted();
                } };
                if (option_was_set("ollama-usage-range") || option_was_set("ollama-usage-scope")
                    || option_was_set("ollama-usage-group-by"))
                {
                    boost::nowide::cerr << "Ollama usage 用 options は balance show では使用できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.command_mode = CommandMode::kGetOllamaBalance;
            }
            cfg.llm.backend_name = "ollama";
            if (cfg.backend_connection.api_key.empty())
            {
                boost::nowide::cerr << command << " show には --api-key が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (vm.at("backend-host").defaulted()) cfg.backend_connection.host = "https://ollama.com";
            if (!cfg.backend_connection.host.starts_with("https://"))
            {
                boost::nowide::cerr << command << " show には https:// を含む --backend-host が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "443" : cfg.backend_connection.port;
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
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "11434" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kGetOllamaCloudStatus;
            return ParseResult::kSuccess;
        }
        if (command == "account")
        {
            const auto backend_iterator{ vm.find("backend") };
            if ((action != "show" && action != "signout" && action != "disconnect") || backend_iterator == vm.end()
                || backend_iterator->second.as<std::string>() != "ollama")
            {
                boost::nowide::cerr << "account show|signout|disconnect は --backend ollama が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "disconnect" && cfg.ollama.account_encoded_key.empty())
            {
                boost::nowide::cerr << "account disconnect には --ollama-account-encoded-key が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "ollama";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "11434" : cfg.backend_connection.port;
            cfg.command_mode = action == "show" ? CommandMode::kGetOllamaAccount
                : action == "signout" ? CommandMode::kSignoutOllamaAccount : CommandMode::kDisconnectOllamaAccount;
            return ParseResult::kSuccess;
        }
        if (command == "blobs")
        {
            const auto backend_iterator{ vm.find("backend") };
            const std::string& digest{ cfg.ollama.blob_digest };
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
                boost::nowide::cerr << "blobs exists|create は Ollama と digest を必要とし、create には --request-body-file が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "ollama";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "11434" : cfg.backend_connection.port;
            cfg.command_mode = action == "exists" ? CommandMode::kCheckOllamaBlob : CommandMode::kCreateOllamaBlob;
            return ParseResult::kSuccess;
        }
        if (command == "web")
        {
            const auto backend_iterator{ vm.find("backend") };
            if (action == "search" && backend_iterator != vm.end()
                && backend_iterator->second.as<std::string>() == "koboldcpp")
            {
                if (cfg.llm.web_query.empty())
                {
                    boost::nowide::cerr << "web search requires --query.\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "koboldcpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kSearchKcWeb;
                return ParseResult::kSuccess;
            }
            if ((action != "search" && action != "fetch") || backend_iterator == vm.end()
                || backend_iterator->second.as<std::string>() != "ollama")
            {
                boost::nowide::cerr << "web search|fetch requires --backend ollama.\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.ollama.web_target != "hosted" && cfg.ollama.web_target != "local")
            {
                boost::nowide::cerr << "--ollama-web-target must be hosted or local.\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "search")
            {
                if (cfg.llm.web_query.empty() || cfg.ollama.web_max_results < 1
                    || cfg.ollama.web_max_results > 10)
                {
                    boost::nowide::cerr << "web search requires a query, max-results from 1 to 10, and no URL.\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.command_mode = CommandMode::kSearchOllamaWeb;
            }
            else
            {
                if (cfg.ollama.web_url.empty())
                {
                    boost::nowide::cerr << "web fetch requires a URL and does not accept search options.\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!IsAbsoluteHttpUrl(cfg.ollama.web_url))
                {
                    boost::nowide::cerr << "web fetch URL must be an absolute HTTP or HTTPS URL.\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.command_mode = CommandMode::kFetchOllamaWeb;
            }
            if (cfg.ollama.web_target == "local" && !cfg.backend_connection.api_key.empty())
            {
                boost::nowide::cerr << "Ollama local web APIs do not accept --api-key; use --ollama-web-target hosted for authenticated web APIs.\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.ollama.web_target == "hosted" && cfg.backend_connection.api_key.empty())
            {
                boost::nowide::cerr << "Ollama hosted web APIs require --api-key.\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "ollama";
            if (cfg.ollama.web_target == "hosted")
            {
                if (vm.at("backend-host").defaulted()) cfg.backend_connection.host = "https://ollama.com";
                if (!cfg.backend_connection.host.starts_with("https://"))
                {
                    boost::nowide::cerr << "Ollama hosted web APIs require an https:// --backend-host.\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "443" : cfg.backend_connection.port;
            }
            else
            {
                if (vm.at("backend-host").defaulted()) cfg.backend_connection.host = "http://localhost";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "11434" : cfg.backend_connection.port;
            }
            return ParseResult::kSuccess;
        }

        return ParseResult::kProgramOptionsError;
    }
}
