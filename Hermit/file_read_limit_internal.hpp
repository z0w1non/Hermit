#ifndef HERMIT_FILE_READ_LIMIT_INTERNAL_HPP
#define HERMIT_FILE_READ_LIMIT_INTERNAL_HPP

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>

namespace hermit::filesystem::internal
{
    // An empty optional indicates that the file exceeded the supplied limit.
    [[nodiscard]] std::optional<std::string> ReadBinaryFileLimited(const std::filesystem::path& path,
        std::size_t limit);
}

#endif
