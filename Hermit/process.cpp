#include "runtime.hpp"
#include "app_types.hpp"
#include "value.hpp"
#include "log.hpp"
#include "command_line.hpp"
#include "builtin.hpp"
#include <algorithm>
#include <chrono>
#include <memory>
#include <regex>
#include <thread>
#include <boost/algorithm/string.hpp>
#include <boost/predef.h>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/scope/scope_exit.hpp>
#include <boost/scope/defer.hpp>
#include <boost/process/v2/execute.hpp>
#include <boost/process/v2/process.hpp>
#include <boost/process/v2/stdio.hpp>
#include "platform.hpp"
#if BOOST_OS_WINDOWS
#include <boost/process/v2/windows/creation_flags.hpp>
#endif

#if BOOST_OS_WINDOWS
#include <io.h>
#else
#include <unistd.h>
#endif

namespace hermit
{
    void SetPhaseVariables(const std::vector<std::string>& phases, std::size_t phase_index, Context& ctx)
    {
        if (phase_index >= phases.size())
        {
            hermit::ThrowException(LogicError{});
        }

        ctx.erase("prev_phase");
        ctx.erase("next_phase");

        if (phase_index > 0)
        {
            ctx.set("prev_phase", phases[phase_index - 1]);
        }

        ctx.set("phase", phases[phase_index]);

        if (phase_index + 1 < phases.size())
        {
            ctx.set("next_phase", phases[phase_index + 1]);
        }
    }

    void SetStaticBuiltinVariables(Config& cfg)
    {
        cfg.ctx.set("stdin", builtin::Stdin(cfg));
    }

    void SetDynamicBuiltinVariables(Config& cfg)
    {
        cfg.ctx.set("date", builtin::Date());
        cfg.ctx.set("time", builtin::Time());
        cfg.ctx.set("datetime", builtin::DateTime());
    }

    void SetParagraphsToPhases(const std::vector<Item>& paragraphs, std::vector<std::string>& phases)
    {
        for (const Item& paragraph : paragraphs)
        {
            std::string temp{ paragraph.head };
            for (const std::string& description : paragraph.descriptions)
            {
                temp += "\n";
                temp += description;
            }
            phases.push_back(temp);
        }
    }

    std::string SanitizeAsFilename(std::string_view name)
    {
        const std::regex illegal_chars{ R"([\\/:*?"<>|#])" };
        std::string sanitized{ name.begin(), name.end() };
        std::replace(sanitized.begin(), sanitized.end(), ' ', '_');
        sanitized = std::regex_replace(sanitized, illegal_chars, "");
        boost::algorithm::trim(sanitized);
        if (sanitized == "." || sanitized == "..")
        {
            sanitized.clear();
        }
        return sanitized;
    }

    std::string_view LanguageIdentifierToExtension(std::string_view language_identifier)
    {
        using Map = StringViewUnorderedMap<std::string_view>;
        static const Map map
        {
            { "assembly", ".asm" },
            { "bash", ".sh" },
            { "bat", ".bat" },
            { "batch", ".bat" },
            { "c", ".c" },
            { "clojure", ".clj" },
            { "cmake", "CMakeLists.txt" },
            { "cmd", ".cmd" },
            { "cpp", ".cpp" },
            { "csharp", ".cs" },
            { "css", ".css" },
            { "csv", ".csv" },
            { "dart", ".dart" },
            { "diff", ".diff" },
            { "dockerfile", "Dockerfile" },
            { "elixir", ".ex" },
            { "erlang", ".erl" },
            { "fish", ".fish" },
            { "fortran", ".f90" },
            { "fsharp", ".fs" },
            { "go", ".go" },
            { "graphql", ".graphql" },
            { "haskell", ".hs" },
            { "html", ".html" },
            { "ini", ".ini" },
            { "java", ".java" },
            { "javascript", ".js" },
            { "json", ".json" },
            { "jsonc", ".jsonc" },
            { "jsx", ".jsx" },
            { "kotlin", ".kt" },
            { "latex", ".tex" },
            { "less", ".less" },
            { "lua", ".lua" },
            { "makefile", "Makefile" },
            { "markdown", ".md" },
            { "perl", ".pl" },
            { "php", ".php" },
            { "powershell", ".ps1" },
            { "python", ".py" },
            { "r", ".r" },
            { "ruby", ".rb" },
            { "rust", ".rs" },
            { "sass", ".sass" },
            { "scala", ".scala" },
            { "scss", ".scss" },
            { "sh", ".sh" },
            { "sql", ".sql" },
            { "swift", ".swift" },
            { "tex", ".tex" },
            { "toml", ".toml" },
            { "tsv", ".tsv" },
            { "tsx", ".tsx" },
            { "typescript", ".ts" },
            { "vbs", ".vbs" },
            { "xml", ".xml" },
            { "yaml", ".yaml" },
            { "zsh", ".zsh" },
            { "plaintext", ".txt" }
        };
        if (const Map::const_iterator iter{ map.find(language_identifier) }; iter != map.end())
        {
            return iter->second;
        }
        return std::string_view{};
    }

    bool WaitForPort(const std::string& host, const std::string& port, unsigned int max_retries, unsigned int wait_ms)
    {
        const std::shared_ptr<boost::system::error_code> connect_error{ std::make_shared<boost::system::error_code>() };
        return WaitForPort(host, port, max_retries, wait_ms,
            [connect_error](std::string_view host_name, std::string_view service)
            {
                const std::shared_ptr<boost::asio::io_context> ctx{ std::make_shared<boost::asio::io_context>() };
                boost::asio::ip::tcp::resolver resolver{ *ctx };
                boost::system::error_code resolve_error;
                const boost::asio::ip::tcp::resolver::results_type results{ resolver.resolve(host_name, service, resolve_error) };
                if (resolve_error || results.empty())
                {
                    hermit::ThrowException(DnsResolveException{} << error_info::asio::ErrorCode{ resolve_error });
                }

                const boost::asio::ip::tcp::endpoint endpoint{ *results.begin() };
                return [ctx, endpoint, connect_error]()
                {
                    boost::asio::ip::tcp::socket socket{ *ctx };
                    socket.connect(endpoint, *connect_error);
                    if (!*connect_error)
                    {
                        socket.close();
                        return true;
                    }
                    return false;
                };
            },
            [host, port, max_retries, connect_error](unsigned int retries, unsigned int delay_ms)
            {
                HERMIT_LOG(trace) << "[Waiting " << (retries + 1) << "/" << max_retries << "] "
                    << host << ":" << port << " (" << connect_error->message() << ")";
                std::this_thread::sleep_for(std::chrono::milliseconds{ delay_ms });
            });
    }

    bool WaitForPort(unsigned int max_retries, unsigned int wait_ms, const PortConnector& connector, const WaitCallback& wait)
    {
        for (unsigned int retries{}; retries < max_retries; ++retries)
        {
            if (connector())
            {
                return true;
            }

            wait(retries, wait_ms);
        }
        return false;
    }

    bool WaitForPort(std::string_view host, std::string_view port, unsigned int max_retries, unsigned int wait_ms, const PortConnectorFactory& connector_factory, const WaitCallback& wait)
    {
        const PortConnector connector{ connector_factory(host, port) };
        return WaitForPort(max_retries, wait_ms, connector, wait);
    }

    void CreateProcessAsync(std::string_view excutable_file, const std::vector<std::string>& arguments)
    {
        CreateProcessAsync(excutable_file, arguments,
            [](std::string_view executable_file, const std::vector<std::string>& process_arguments)
            {
                namespace process = boost::process::v2;
                boost::asio::io_context ctx;
                process::process proc{ ctx, executable_file, process_arguments, process::windows::create_new_console };
                proc.detach();
            });
    }

    void CreateProcessAsync(std::string_view executable_file, const std::vector<std::string>& arguments, const ProcessLauncher& launcher)
    {
        launcher(executable_file, arguments);
    }

    std::size_t TerminateProcessByPath(const std::filesystem::path& executable_file_path)
    {
        std::size_t terminated_count{};

#if BOOST_OS_WINDOWS
        const HANDLE snapshot{ CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0) };
        if (snapshot == INVALID_HANDLE_VALUE)
        {
            return 0;
        }
        BOOST_SCOPE_DEFER[snapshot]{ CloseHandle(snapshot); };

        const DWORD current_pid{ GetCurrentProcessId() };

        PROCESSENTRY32W entry;
        entry.dwSize = sizeof(PROCESSENTRY32W);

        if (Process32FirstW(snapshot, &entry))
        {
            do
            {
                if (entry.th32ProcessID == current_pid)
                {
                    continue;
                }

                const HANDLE process{ OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, entry.th32ProcessID) };
                if (process != nullptr)
                {
                    BOOST_SCOPE_DEFER[process]{ CloseHandle(process); };
                    wchar_t current_path_buffer[MAX_PATH]{};
                    DWORD size{ MAX_PATH };

                    if (QueryFullProcessImageNameW(process, 0, current_path_buffer, &size))
                    {
                        const std::filesystem::path current_path{ current_path_buffer };
                        const std::wstring current_target
                        {
                            executable_file_path.has_parent_path()
                            ? current_path.wstring()
                            : current_path.filename().wstring()
                        };

                        if (boost::algorithm::iequals(current_target, executable_file_path.wstring()))
                        {
                            if (::TerminateProcess(process, 1))
                            {
                                terminated_count += 1;
                            }
                        }
                    }
                }

            } while (Process32NextW(snapshot, &entry));
        }
#endif

        return terminated_count;
    }

} // namespace Hermit
