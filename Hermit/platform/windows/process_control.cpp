#include "platform/platform_process_adapter.hpp"
#include "platform/windows/windows_api.hpp"

#include <filesystem>
#include <string>

#include <boost/algorithm/string.hpp>
#include <boost/predef.h>
#include <boost/scope/defer.hpp>

namespace hermit
{
    std::size_t platform::TerminateProcessByPath(const std::filesystem::path& executable_file_path)
    {
        const HANDLE snapshot{ CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0) };
        if (snapshot == INVALID_HANDLE_VALUE)
        {
            return 0;
        }
        BOOST_SCOPE_DEFER[snapshot]{ CloseHandle(snapshot); };

        const DWORD current_pid{ GetCurrentProcessId() };
        PROCESSENTRY32W entry;
        entry.dwSize = sizeof(PROCESSENTRY32W);
        std::size_t terminated_count{};

        if (Process32FirstW(snapshot, &entry))
        {
            do
            {
                if (entry.th32ProcessID == current_pid)
                {
                    continue;
                }

                const HANDLE process{ OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, entry.th32ProcessID) };
                if (process == nullptr)
                {
                    continue;
                }
                BOOST_SCOPE_DEFER[process]{ CloseHandle(process); };
                wchar_t current_path_buffer[MAX_PATH]{};
                DWORD size{ MAX_PATH };
                if (!QueryFullProcessImageNameW(process, 0, current_path_buffer, &size))
                {
                    continue;
                }

                const std::filesystem::path current_path{ current_path_buffer };
                const std::wstring current_target
                {
                    executable_file_path.has_parent_path()
                    ? current_path.wstring()
                    : current_path.filename().wstring()
                };
                if (boost::algorithm::iequals(current_target, executable_file_path.wstring())
                    && ::TerminateProcess(process, 1))
                {
                    ++terminated_count;
                }
            } while (Process32NextW(snapshot, &entry));
        }
        return terminated_count;
    }
}
