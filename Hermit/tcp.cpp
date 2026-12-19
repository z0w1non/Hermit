#include "tcp.hpp"
#include "public_http_api.hpp"
#include "http_headers_internal.hpp"
#include "errors.hpp"
#include "log.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <boost/asio/steady_timer.hpp>
#include <boost/beast/version.hpp>

namespace hermit
{
    namespace
    {
        std::uint64_t NextRequestId()
        {
            static std::atomic_uint64_t sequence{};
            return ++sequence;
        }

        // Run asynchronous Beast operations to completion on this transport's
        // context so its logical-operation deadlines also apply to blocking callers.
        template<class Start>
        void RunTcpOperation(boost::asio::io_context& context, boost::beast::error_code& error, Start&& start)
        {
            error = {};
            context.restart();
            start([&error](boost::beast::error_code result, auto&&...) { error = result; });
            context.run();
        }

        void ValidateTcpRequestHeaders(const Tcp::Request& request)
        {
            for (const auto& field : request.base())
            {
                const auto value{ field.value() };
                if (!public_api::internal::IsValidHttpHeaderValue({ value.data(), value.size() }))
                    throw std::invalid_argument{ "HTTP header contains an invalid control character" };
            }
        }

        bool IsInterimResponse(unsigned status)
        {
            return status >= 100 && status < 200 && status != 101;
        }

    }

    Tcp::Tcp()
    {
    }

    Tcp::~Tcp()
    {
        Close();
    }

    void Tcp::Connect(std::string_view host, std::string_view port, bool log_connection)
    {
        const auto started{ std::chrono::steady_clock::now() };
        log_connection_ = log_connection;
        if (log_connection_) { HERMIT_LOG(debug) << "Resolving backend address"; }
        if (deadline_ && started >= *deadline_)
            hermit::ThrowException(DnsResolveException{} << error_info::beast::ErrorCode{ boost::asio::error::timed_out }
                << error_info::Description{ "Backend address resolution timed out." });
        boost::asio::ip::tcp::resolver resolver{ ioc_ };
        boost::asio::ip::tcp::resolver::results_type endpoints;
        boost::asio::steady_timer timer{ ioc_ };
        bool timed_out{};
        ioc_.restart();
        if (deadline_)
        {
            timer.expires_at(*deadline_);
            timer.async_wait([&](const boost::system::error_code& error)
            {
                if (!error)
                {
                    timed_out = true;
                    resolver.cancel();
                }
            });
        }
        resolver.async_resolve(host, port, [&](const boost::system::error_code& error,
            boost::asio::ip::tcp::resolver::results_type results)
        {
            error_code_ = error;
            endpoints = std::move(results);
            if (deadline_) timer.cancel();
        });
        ioc_.run();
        if (timed_out)
            hermit::ThrowException(DnsResolveException{} << error_info::beast::ErrorCode{ boost::asio::error::timed_out }
                << error_info::Description{ "Backend address resolution timed out." });
        if (error_code_)
            hermit::ThrowException(DnsResolveException{} << error_info::beast::ErrorCode{ error_code_ });
        RunTcpOperation(ioc_, error_code_, [&](auto handler) { tcp_stream_.async_connect(endpoints, std::move(handler)); });
        if (error_code_)
        {
            const auto error{ error_code_ };
            boost::system::error_code ignored;
            tcp_stream_.socket().close(ignored);
            hermit::ThrowException
            (
                ConnectException{}
                << error_info::beast::ErrorCode{ error }
                << error_info::Host{ std::string{ host } }
                << error_info::Port{ std::string{ port } }
            );
        }
        connected_ = true;
        const auto elapsed{ std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started) };
        if (log_connection_) { HERMIT_LOG(debug) << "Backend connection established (" << elapsed.count() << " ms)"; }
        if (log_connection) { HERMIT_LOG(info) << "Connecting to backend"; }
    }

    void Tcp::Close() noexcept
    {
        if (connected_)
        {
            tcp_stream_.socket().shutdown(boost::asio::ip::tcp::socket::shutdown_both, error_code_);
            tcp_stream_.socket().close(error_code_);
            connected_ = false;
        }
    }

    void Tcp::EnsureSuccess(const Response& response)
    {
        if (response.result_int() < 200 || response.result_int() >= 300)
        {
            public_api::HttpResponseData result;
            result.status_code = static_cast<int>(response.result_int());
            for (const auto& field : response.base())
                result.headers.emplace_back(std::string{ field.name_string() }, std::string{ field.value() });
            public_api::EnsureSuccess(result);
        }
    }

    Tcp::Response Tcp::PerformRequest(const Tcp::Request& request, bool ensure_success)
    {
        ValidateTcpRequestHeaders(request);
        const auto started{ std::chrono::steady_clock::now() };
        const auto request_id{ NextRequestId() };
        if (log_connection_) { HERMIT_LOG(debug) << "Request " << request_id << ": sending"; }
        RunTcpOperation(ioc_, error_code_, [&](auto handler)
        { boost::beast::http::async_write(tcp_stream_, request, std::move(handler)); });
        if (error_code_)
        {
            const auto error{ error_code_ };
            Close();
            hermit::ThrowException
            (
                HttpSendException{} << error_info::beast::ErrorCode{ error }
            );
        }

        if (log_connection_) { HERMIT_LOG(debug) << "Request " << request_id << ": receiving"; }
        boost::beast::flat_buffer buffer;
        unsigned interim_count{};
        while (true)
        {
            boost::beast::http::response_parser<Body> parser;
            parser.body_limit(kMaxResponseBodySize);
            if (request.method() == boost::beast::http::verb::head) parser.skip(true);
            RunTcpOperation(ioc_, error_code_, [&](auto handler)
            { boost::beast::http::async_read(tcp_stream_, buffer, parser, std::move(handler)); });
            if (error_code_)
            {
                const auto error{ error_code_ };
                Close();
                hermit::ThrowException(HttpReceiveException{} << error_info::beast::ErrorCode{ error });
            }
            if (IsInterimResponse(parser.get().result_int()))
            {
                if (++interim_count > 16)
                {
                    Close();
                    hermit::ThrowException(HttpReceiveException{});
                }
                continue;
            }
            Response response{ parser.release() };
            const auto elapsed{ std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started) };
            if (log_connection_) { HERMIT_LOG(debug) << "Request " << request_id << ": response received (" << elapsed.count() << " ms)"; }
            if (ensure_success) EnsureSuccess(response);
            return response;
        }
    }

    Tcp::StreamResponse Tcp::StreamRequest(const Tcp::Request& request, const StreamHandler& handler)
    {
        ValidateTcpRequestHeaders(request);
        if (!handler) throw std::invalid_argument{ "HTTP stream handler is required" };
        const auto request_id{ NextRequestId() };
        if (log_connection_) { HERMIT_LOG(debug) << "Request " << request_id << ": sending stream request"; }
        RunTcpOperation(ioc_, error_code_, [&](auto handler)
        { boost::beast::http::async_write(tcp_stream_, request, std::move(handler)); });
        if (error_code_)
        {
            const auto error{ error_code_ };
            Close();
            hermit::ThrowException(HttpSendException{} << error_info::beast::ErrorCode{ error });
        }
        if (log_connection_) { HERMIT_LOG(debug) << "Request " << request_id << ": receiving stream"; }
        boost::beast::flat_buffer buffer;
        using Parser = boost::beast::http::response_parser<boost::beast::http::buffer_body>;
        std::optional<Parser> active_parser;
        unsigned interim_count{};
        while (true)
        {
            auto& parser{ active_parser.emplace() };
            parser.body_limit(kMaxResponseBodySize);
            if (request.method() == boost::beast::http::verb::head) parser.skip(true);
            RunTcpOperation(ioc_, error_code_, [&](auto handler)
            { boost::beast::http::async_read_header(tcp_stream_, buffer, parser, std::move(handler)); });
            if (error_code_)
            {
                const auto error{ error_code_ };
                Close();
                hermit::ThrowException(HttpReceiveException{} << error_info::beast::ErrorCode{ error });
            }
            if (!IsInterimResponse(parser.get().result_int())) break;
            if (++interim_count > 16)
            {
                Close();
                hermit::ThrowException(HttpReceiveException{});
            }
        }
        auto& parser{ *active_parser };
        const auto status{ parser.get().result() };
        const unsigned version{ parser.get().version() };
        if (parser.get().result_int() < 200 || parser.get().result_int() >= 300)
        {
            StreamResponse response{ status, version };
            response.base() = parser.get().base();
            // The error body is deliberately not delivered to the stream handler.
            // Close the connection so unread bytes cannot affect a subsequent request.
            Close();
            return response;
        }
        std::array<char, 16 * 1024> chunk{};
        while (!parser.is_done())
        {
            parser.get().body().data = chunk.data();
            parser.get().body().size = chunk.size();
            RunTcpOperation(ioc_, error_code_, [&](auto handler)
            { boost::beast::http::async_read_some(tcp_stream_, buffer, parser, std::move(handler)); });
            const std::size_t bytes_read{ chunk.size() - parser.get().body().size };
            bool proceed{ true };
            if (bytes_read > 0)
            {
                try { proceed = handler(std::string_view{ chunk.data(), bytes_read }); }
                catch (...)
                {
                    Close();
                    throw;
                }
            }
            if (!proceed)
            {
                Close();
                break;
            }
            if (error_code_ == boost::beast::http::error::need_buffer)
            {
                error_code_ = {};
            }
            else if (error_code_)
            {
                const auto error{ error_code_ };
                Close();
                hermit::ThrowException(HttpReceiveException{} << error_info::beast::ErrorCode{ error });
            }
        }
        StreamResponse response{ status, version };
        response.base() = parser.get().base();
        return response;
    }

    Tcp::Request Tcp::MakeRequest
    (
        boost::beast::http::verb method,
        std::string_view host,
        std::string_view target,
        std::optional<std::string_view> content_type,
        std::optional<std::string_view> body
    )
    {
        Request request{ method, target, 11 };
        request.set(boost::beast::http::field::host, host);
        request.set(boost::beast::http::field::user_agent, BOOST_BEAST_VERSION_STRING);
        if (content_type)
        {
            request.set(boost::beast::http::field::content_type, *content_type);
        }
        if (body)
        {
            request.body() = *body;
        }
        return request;
    }

    Tcp::Request Tcp::MakePostJsonRequest
    (
        std::string_view host,
        std::string_view target,
        std::string_view body
    )
    {
        return MakeRequest(boost::beast::http::verb::post, host, target, "application/json; charset=UTF-8", body);
    }

    Tcp::Request Tcp::MakeGetJsonRequest
    (
        std::string_view host,
        std::string_view target
    )
    {
        return MakeRequest(boost::beast::http::verb::get, host, target, "application/json; charset=UTF-8", std::nullopt);
    }

} // namespace Hermit
