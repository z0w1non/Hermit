#include "log.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "value.hpp"
#include <boost/log/core.hpp>
#include <boost/log/attributes.hpp>
#include <boost/log/expressions.hpp>
#include <boost/log/sinks.hpp>
#include <boost/log/sinks/text_file_backend.hpp>
#include <boost/log/sources/severity_logger.hpp>
#include <boost/log/support/date_time.hpp>
#include <boost/log/utility/setup/console.hpp>
#include <boost/log/utility/setup/file.hpp>
#include <boost/shared_ptr.hpp>
#include <boost/make_shared.hpp>
#include <boost/nowide/fstream.hpp>
#include <iostream>

namespace hermit
{
    namespace log
    {
        using TextOstreamBackend = boost::log::sinks::text_ostream_backend;
        using SynchronousSink = boost::log::sinks::synchronous_sink<TextOstreamBackend>;
#if defined(HERMIT_LOGGING_SOURCE_LOCATION)
        LocationScopeGuard::LocationScopeGuard(const char* file, int line, const char* function)
            : core(boost::log::core::get())
            , file_iterator{ core->add_thread_attribute("File", boost::log::attributes::make_constant(file)).first }
            , line_iterator{ core->add_thread_attribute("Line", boost::log::attributes::make_constant(line)).first }
            , function_iterator{ core->add_thread_attribute("Function", boost::log::attributes::make_constant(function)).first }
        {
        }

        LocationScopeGuard::~LocationScopeGuard()
        {
            core->remove_thread_attribute(file_iterator);
            core->remove_thread_attribute(line_iterator);
            core->remove_thread_attribute(function_iterator);
        }
#endif

        template<typename Sink>
        void SetFormatter(Sink& sink)
        {
            sink->set_formatter
            (
                boost::log::expressions::stream
                << boost::log::expressions::format_date_time<boost::posix_time::ptime>("TimeStamp", "%Y-%m-%d %H:%M:%S") << " "
                << "[" << boost::log::trivial::severity << "] "
#if defined(HERMIT_LOGGING_SOURCE_LOCATION)
                << "[" << boost::log::expressions::attr<std::string>("File")
                << "(" << boost::log::expressions::attr<int>("Line") << ") "
                << boost::log::expressions::attr<std::string>("Function") << ")] "
#endif
                << boost::log::expressions::smessage
            );
            boost::log::core::get()->add_global_attribute("TimeStamp", boost::log::attributes::local_clock());
        }

        boost::shared_ptr<SynchronousSink> CreateStreamSink(const boost::shared_ptr<std::ostream>& ostream)
        {
            const boost::shared_ptr<TextOstreamBackend> backend{ boost::make_shared<TextOstreamBackend>() };
            backend->add_stream(ostream);
            backend->auto_flush(true);

            const boost::shared_ptr<SynchronousSink> sink{ boost::make_shared<SynchronousSink>(backend) };
            SetFormatter(sink);
            return sink;
        }

        std::shared_ptr<std::ostream> CreateStream(const std::filesystem::path& log, const StreamFactory& factory)
        {
            std::shared_ptr<std::ostream> ostream{ factory(log) };
            if (!ostream || !*ostream)
            {
                hermit::ThrowException(FileOpenException{} << error_info::Path{ log });
            }
            return ostream;
        }

        boost::shared_ptr<SynchronousSink> CreateFileSink(const std::filesystem::path& log,
            const StreamFactory& factory)
        {
            const std::shared_ptr<std::ostream> ostream{ CreateStream(log, factory) };
            const boost::shared_ptr<std::ostream> boost_ostream{ ostream.get(), [keep_alive = std::move(ostream)](std::ostream*) {} };
            return CreateStreamSink(boost_ostream);
        }

        boost::shared_ptr<SynchronousSink> CreateCoutSink()
        {
            const boost::shared_ptr<std::ostream> cerr_stream{ &std::cerr, boost::null_deleter{} };
            const boost::shared_ptr<SynchronousSink> sink{ CreateStreamSink(cerr_stream) };
            sink->set_filter(boost::log::trivial::severity < boost::log::trivial::error);
            return sink;
        }

        void InitLogCout()
        {
            const boost::shared_ptr<SynchronousSink> sink{ CreateCoutSink() };
            SetFormatter(sink);
            boost::log::core::get()->add_sink(sink);
        }

        void InitLogFile(const std::filesystem::path& log)
        {
            InitLogFile(log, [](const std::filesystem::path& path)
            {
                filesystem::CreateParentDirectories(path);
                const std::shared_ptr<boost::nowide::ofstream> output{ std::make_shared<boost::nowide::ofstream>(path, std::ios::app) };
                if (!output->is_open())
                {
                    hermit::ThrowException(FileOpenException{} << error_info::Path{ path });
                }
                return output;
            });
        }

        void InitLogFile(const std::filesystem::path& log, const StreamFactory& factory)
        {
            const boost::shared_ptr<SynchronousSink> sink{ CreateFileSink(log, factory) };
            SetFormatter(sink);
            boost::log::core::get()->add_sink(sink);
        }

        SeverityLevel StringToSeverityLevel(std::string_view log_level)
        {
            using Map = StringUnorderedMap<SeverityLevel>;
            static const Map map
            {
                { "trace", SeverityLevel::kTrace },
                { "debug", SeverityLevel::kDebug },
                { "info", SeverityLevel::kInfo },
                { "warning", SeverityLevel::kWarning },
                { "error", SeverityLevel::kError },
                { "fatal", SeverityLevel::kFatal }
            };
            if (const Map::const_iterator iter{ map.find(log_level) }; iter != map.end())
            {
                return iter->second;
            }
            hermit::ThrowException(LogicError{} << error_info::Description{ "Unknown logging severity level" });
        }

        void InitLog(bool verbose, const std::optional<std::filesystem::path> log_file, const SeverityLevel log_level)
        {
            boost::log::core::get()->remove_all_sinks();
            const boost::log::trivial::severity_level boost_log_level{ [&log_level]
            {
                switch (log_level)
                {
                case SeverityLevel::kTrace: return boost::log::trivial::trace;
                case SeverityLevel::kDebug: return boost::log::trivial::debug;
                case SeverityLevel::kInfo: return boost::log::trivial::info;
                case SeverityLevel::kWarning: return boost::log::trivial::warning;
                case SeverityLevel::kError: return boost::log::trivial::error;
                case SeverityLevel::kFatal: return boost::log::trivial::fatal;
                }
                return boost::log::trivial::info;
            }() };
            boost::log::core::get()->set_filter(boost::log::trivial::severity >= boost_log_level);
            if (verbose)
            {
                log::InitLogCout();
            }
            if (log_file)
            {
                log::InitLogFile(*log_file);
            }
        }
    } // namespace log
} // namespace Hermit
