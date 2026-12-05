#ifndef HERMIT_PLATFORM_PROCESS_ADAPTER_HPP
#define HERMIT_PLATFORM_PROCESS_ADAPTER_HPP

#include <cstddef>
#include <filesystem>

namespace hermit::platform
{
    std::size_t TerminateProcessByPath(const std::filesystem::path& executable_file_path);
}

#endif
