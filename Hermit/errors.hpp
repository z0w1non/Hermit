#ifndef HERMIT_ERRORS_HPP
#define HERMIT_ERRORS_HPP

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <filesystem>
#include <exception>
#include <string>
#include <type_traits>

#include <boost/system/error_code.hpp>
#include <boost/current_function.hpp>
#include <boost/exception/all.hpp>
#include <boost/stacktrace.hpp>

namespace hermit
{
    struct Exception : virtual boost::exception, virtual std::exception { Exception(); };
    struct RuntimeException : Exception {};
    struct LogicError : Exception {};
    struct IoException : RuntimeException {};
    struct FileOpenException : IoException {};
    struct SocketException : RuntimeException {};
    struct TextGenerationException : RuntimeException {};
    struct ImageGenerationException : RuntimeException {};
    struct ComfyUiGenerationException : RuntimeException {};
    struct SyntaxException : RuntimeException {};
    struct JsonParseException : RuntimeException {};
    struct MacroException : RuntimeException {};
    struct CommandLineException : RuntimeException {};
    struct DnsResolveException : RuntimeException {};
    struct ConnectException : RuntimeException {};
    struct HttpSendException : RuntimeException {};
    struct HttpReceiveException : RuntimeException {};
    struct HttpStatusException : RuntimeException {};
    struct PngException : RuntimeException {};
    enum class FailureOrigin { kBackendResponse };

    namespace error_info
    {
        using Stacktrace = boost::error_info<struct TagStacktrace, boost::stacktrace::stacktrace>;
        using Description = boost::error_info<struct TagDescription, std::string>;
        using FailureExitStatus = boost::error_info<struct TagFailureExitStatus, int>;
        using Origin = boost::error_info<struct TagFailureOrigin, FailureOrigin>;
        using NestedException = boost::error_info<struct TagNestedException, boost::exception_ptr>;
        using Path = boost::error_info<struct TagFilePath, std::filesystem::path>;
        using Host = boost::error_info<struct TagHost, std::string>;
        using Port = boost::error_info<struct TagPort, std::string>;
        namespace asio { using ErrorCode = boost::error_info<struct TagErrorCode, boost::system::error_code>; }
        namespace http { namespace response {
            using Status = boost::error_info<struct TagStatusInt, int>;
            using Reason = boost::error_info<struct TagResultInt, std::string>;
        }}
        namespace beast { using ErrorCode = boost::error_info<struct TagErrorCode, boost::system::error_code>; }
        namespace macro {
            using Name = boost::error_info<struct TagName, std::string>;
            using Arguments = boost::error_info<struct TagArguments, std::string>;
        }
        namespace system { using ErrorCode = boost::error_info<struct TagErrorCode, boost::system::error_code>; }
    }

    template<typename Exception>
    [[noreturn]] void ThrowException(const Exception& e, const boost::source_location& location = BOOST_CURRENT_LOCATION)
    {
        constexpr int exit_status{ std::is_base_of_v<RuntimeException, Exception> && !std::is_base_of_v<LogicError, Exception> ? 1 : 70 };
        boost::throw_exception(boost::enable_error_info(e) << error_info::FailureExitStatus{ exit_status }, location);
    }

    // Keep the existing exception type for callers that catch CommandLineException.
    [[noreturn]] inline void ThrowBackendResponse(const std::string& message)
    {
        ThrowException(CommandLineException{} << error_info::Description{ message }
            << error_info::Origin{ FailureOrigin::kBackendResponse });
    }

    template<typename Exception>
    [[noreturn]] void ThrowNestedException(const Exception& e, const boost::source_location& location = BOOST_CURRENT_LOCATION)
    {
        if (boost::exception_ptr ptr{ boost::current_exception() }; ptr)
        {
            constexpr int exit_status{ std::is_base_of_v<RuntimeException, Exception> && !std::is_base_of_v<LogicError, Exception> ? 1 : 70 };
            boost::throw_exception(boost::enable_error_info(e) << error_info::NestedException{ ptr }
                << error_info::FailureExitStatus{ exit_status }, location);
        }
        boost::throw_exception(LogicError{} << error_info::Description{ "ThrowNestedException must be called within catch block" }, location);
    }
}

#endif
