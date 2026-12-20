#ifndef HERMIT_TEST_SCOPED_TEMP_DIRECTORY_HPP
#define HERMIT_TEST_SCOPED_TEMP_DIRECTORY_HPP

#include <filesystem>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace hermit::test
{
    class ScopedTempDirectory
    {
    public:
        ScopedTempDirectory()
        {
            const auto parent{ std::filesystem::temp_directory_path() };
            std::random_device random;
            for (unsigned int attempt{}; attempt < 128U; ++attempt)
            {
                auto candidate{ parent / ("hermit-test-" + std::to_string(random())) };
                std::error_code error;
                if (std::filesystem::create_directory(candidate, error))
                {
                    path_ = std::move(candidate);
                    return;
                }
                if (error && error != std::errc::file_exists)
                    throw std::filesystem::filesystem_error("create test directory", candidate, error);
            }
            throw std::runtime_error("Could not create a unique test directory");
        }

        ScopedTempDirectory(const ScopedTempDirectory&) = delete;
        ScopedTempDirectory& operator=(const ScopedTempDirectory&) = delete;

        ~ScopedTempDirectory() noexcept
        {
            try
            {
                std::error_code error;
                std::filesystem::remove_all(path_, error);
            }
            catch (...) {}
        }

        const std::filesystem::path& path() const noexcept { return path_; }

    private:
        std::filesystem::path path_;
    };
}

#endif
