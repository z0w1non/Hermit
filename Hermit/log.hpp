#ifndef HERMIT_LOG_HPP
#define HERMIT_LOG_HPP

#include <filesystem>
#include <functional>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string_view>
#include <boost/log/trivial.hpp>

#include "log_types.hpp"

#if defined(HERMIT_LOGGING_SOURCE_LOCATION)
#include <boost/log/core.hpp>
#include <boost/log/attributes/attribute_set.hpp>
#include <boost/current_function.hpp>
#endif

namespace hermit
{
    namespace log
    {
        using StreamFactory = std::function<std::shared_ptr<std::ostream>(const std::filesystem::path&)>;
        std::shared_ptr<std::ostream> CreateStream(const std::filesystem::path& log, const StreamFactory& factory);
#if defined(HERMIT_LOGGING_SOURCE_LOCATION)
        struct LocationScopeGuard
        {
            LocationScopeGuard(const char* file, int line, const char* function);
            ~LocationScopeGuard() noexcept;
            LocationScopeGuard(const LocationScopeGuard&) = delete;
            LocationScopeGuard& operator=(const LocationScopeGuard&) = delete;

        private:
            boost::log::core_ptr core;
            boost::log::attribute_set::iterator file_iterator, line_iterator, function_iterator;
            bool file_added{}, line_added{}, function_added{};
            void RemoveAttributes() noexcept;
        };
#endif

        void InitLogCout();
        void InitLogFile(const std::filesystem::path& log);
        void InitLogFile(const std::filesystem::path& log, const StreamFactory& factory);
        SeverityLevel StringToSeverityLevel(std::string_view log_level);
        void InitLog(bool verbose, std::optional<std::filesystem::path> log_file, SeverityLevel log_level);
    } // namespace log

}

#if defined(HERMIT_LOGGING_SOURCE_LOCATION)
#define HERMIT_LOG(lvl) if (hermit::log::LocationScopeGuard location_scope_guard_{__FILE__, __LINE__, BOOST_CURRENT_FUNCTION}; true) BOOST_LOG_TRIVIAL(lvl)
#else
#define HERMIT_LOG(lvl) BOOST_LOG_TRIVIAL(lvl)
#endif

#endif
