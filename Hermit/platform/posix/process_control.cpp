#include "platform/platform_process_adapter.hpp"

#include <charconv>
#include <csignal>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include <sys/types.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <libproc.h>
#elif !defined(__linux__)
#error "The POSIX process adapter supports Linux and macOS."
#endif

namespace hermit
{
    namespace
    {
        bool MatchesExecutable(const std::filesystem::path& actual_path,
            const std::filesystem::path& requested_path)
        {
            if (!requested_path.has_parent_path())
            {
                return actual_path.filename() == requested_path.filename();
            }

            std::error_code error;
            std::filesystem::path normalized_request{ requested_path };
            if (normalized_request.is_relative())
            {
                normalized_request = std::filesystem::absolute(normalized_request, error);
                if (error) return false;
            }
            return actual_path.lexically_normal() == normalized_request.lexically_normal();
        }

        std::size_t SignalMatchingProcesses(const std::filesystem::path& requested_path,
            const std::vector<pid_t>& process_ids)
        {
            std::size_t terminated_count{};
            const pid_t current_process_id{ getpid() };
            for (const pid_t process_id : process_ids)
            {
                if (process_id <= 0 || process_id == current_process_id) continue;

                std::filesystem::path process_path;
#if defined(__APPLE__)
                char path_buffer[PROC_PIDPATHINFO_MAXSIZE]{};
                if (proc_pidpath(process_id, path_buffer, sizeof(path_buffer)) <= 0) continue;
                process_path = path_buffer;
#elif defined(__linux__)
                std::error_code error;
                process_path = std::filesystem::read_symlink(
                    std::filesystem::path{ "/proc" } / std::to_string(process_id) / "exe", error);
                if (error) continue;
#endif
                if (!MatchesExecutable(process_path, requested_path)) continue;
                if (kill(process_id, SIGTERM) == 0) ++terminated_count;
            }
            return terminated_count;
        }
    }

    std::size_t platform::TerminateProcessByPath(const std::filesystem::path& executable_file_path)
    {
        if (executable_file_path.empty()) return 0;

#if defined(__APPLE__)
        const int process_count{ proc_listallpids(nullptr, 0) };
        if (process_count <= 0) return 0;
        std::vector<pid_t> process_ids(static_cast<std::size_t>(process_count) + 64);
        const int listed_process_count{ proc_listallpids(process_ids.data(),
            static_cast<int>(process_ids.size() * sizeof(pid_t))) };
        if (listed_process_count <= 0) return 0;
        process_ids.resize(static_cast<std::size_t>(listed_process_count));
        return SignalMatchingProcesses(executable_file_path, process_ids);
#elif defined(__linux__)
        std::error_code error;
        const std::filesystem::directory_iterator end;
        std::filesystem::directory_iterator iterator{ "/proc", error };
        if (error) return 0;

        std::vector<pid_t> process_ids;
        while (iterator != end)
        {
            const std::string filename{ iterator->path().filename().string() };
            pid_t process_id{};
            const auto [parse_end, parse_error]{ std::from_chars(filename.data(), filename.data() + filename.size(), process_id) };
            if (parse_error == std::errc{} && parse_end == filename.data() + filename.size())
            {
                process_ids.push_back(process_id);
            }
            iterator.increment(error);
            if (error) return 0;
        }
        return SignalMatchingProcesses(executable_file_path, process_ids);
#endif
    }
}
