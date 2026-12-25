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
#include <ostream>
#include <streambuf>

namespace hermit
{
    namespace log
    {
        namespace
        {
            class FileLogBuffer : public std::streambuf
            {
            public:
                explicit FileLogBuffer(std::shared_ptr<std::ostream> stream) : stream_{ std::move(stream) } {}

            private:
                void FallBack() noexcept
                {
                    if (fallback_) return;
                    fallback_ = true;
                    try { std::cerr << "Hermit: warning: file logging is unavailable; continuing with stderr logging.\n"; }
                    catch (...) {}
                }

                std::streamsize xsputn(const char* data, std::streamsize size) override
                {
                    std::streamsize written{};
                    if (!fallback_)
                    {
                        try { written = stream_->rdbuf()->sputn(data, size); }
                        catch (...) { FallBack(); }
                        if (written == size) return written;
                        FallBack();
                    }
                    try { return written + std::cerr.rdbuf()->sputn(data + written, size - written); }
                    catch (...) { return written; }
                }

                int_type overflow(int_type character) override
                {
                    if (traits_type::eq_int_type(character, traits_type::eof())) return traits_type::not_eof(character);
                    const char value{ traits_type::to_char_type(character) };
                    return xsputn(&value, 1) == 1 ? character : traits_type::eof();
                }

                int sync() override
                {
                    if (!fallback_)
                    {
                        try { if (stream_->rdbuf()->pubsync() == 0) return 0; }
                        catch (...) {}
                        FallBack();
                    }
                    try { return std::cerr.rdbuf()->pubsync(); }
                    catch (...) { return -1; }
                }

                std::shared_ptr<std::ostream> stream_;
                bool fallback_{};
            };

            class FileLogStream : public std::ostream
            {
            public:
                explicit FileLogStream(std::shared_ptr<std::ostream> stream)
                    : std::ostream{ nullptr }, buffer_{ std::move(stream) } { rdbuf(&buffer_); }

            private:
                FileLogBuffer buffer_;
            };
        }

        using TextOstreamBackend = boost::log::sinks::text_ostream_backend;
        using SynchronousSink = boost::log::sinks::synchronous_sink<TextOstreamBackend>;
#if defined(HERMIT_LOGGING_SOURCE_LOCATION)
        const char* SourceFileName(const char* file)
        {
            const char* name{ file };
            for (const char* cursor{ file }; *cursor; ++cursor)
                if (*cursor == '/' || *cursor == '\\') name = cursor + 1;
            return name;
        }

        struct LocationScopeGuard::Impl
        {
            boost::log::core_ptr core{ boost::log::core::get() };
            boost::log::attribute_set::iterator file_iterator, line_iterator, function_iterator;
            bool file_added{}, line_added{}, function_added{};
            void RemoveAttributes() noexcept;
        };

        LocationScopeGuard::LocationScopeGuard(const char* file, int line, const char* function)
            : impl_(std::make_unique<Impl>())
        {
            try
            {
                auto file_result{ impl_->core->add_thread_attribute("File", boost::log::attributes::make_constant(SourceFileName(file))) };
                impl_->file_iterator = file_result.first;
                impl_->file_added = file_result.second;
                auto line_result{ impl_->core->add_thread_attribute("Line", boost::log::attributes::make_constant(line)) };
                impl_->line_iterator = line_result.first;
                impl_->line_added = line_result.second;
                auto function_result{ impl_->core->add_thread_attribute("Function", boost::log::attributes::make_constant(function)) };
                impl_->function_iterator = function_result.first;
                impl_->function_added = function_result.second;
            }
            catch (...)
            {
                impl_->RemoveAttributes();
                throw;
            }
        }

        void LocationScopeGuard::Impl::RemoveAttributes() noexcept
        {
            try { if (function_added) core->remove_thread_attribute(function_iterator); } catch (...) {}
            try { if (line_added) core->remove_thread_attribute(line_iterator); } catch (...) {}
            try { if (file_added) core->remove_thread_attribute(file_iterator); } catch (...) {}
        }

        LocationScopeGuard::~LocationScopeGuard() noexcept { impl_->RemoveAttributes(); }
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
                << "[" << boost::log::expressions::attr<const char*>("File")
                << "(" << boost::log::expressions::attr<int>("Line") << ") "
                << boost::log::expressions::attr<const char*>("Function") << ")] "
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
            const std::shared_ptr<std::ostream> ostream{ std::make_shared<FileLogStream>(CreateStream(log, factory)) };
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
            boost::log::core::get()->set_logging_enabled(true);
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
            boost::log::core::get()->set_logging_enabled(true);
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
            boost::log::core::get()->set_logging_enabled(verbose || log_file.has_value());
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
