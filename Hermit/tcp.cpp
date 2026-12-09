#include "tcp.hpp"
#include "errors.hpp"
#include "log.hpp"
#include <array>
#include <stdexcept>
#include <boost/beast/version.hpp>

namespace hermit
{
    Tcp::Tcp()
    {
    }

    Tcp::~Tcp()
    {
        Close();
    }

    void Tcp::Connect(std::string_view host, std::string_view port)
    {
        boost::asio::ip::tcp::resolver resolver{ ioc_ };
        const boost::asio::ip::tcp::resolver::results_type endpoints{ resolver.resolve(host, port) };
        tcp_stream_.connect(endpoints, error_code_);
        if (error_code_)
        {
            hermit::ThrowException
            (
                ConnectException{}
                << error_info::beast::ErrorCode{ error_code_ }
                << error_info::Host{ std::string{ host } }
                << error_info::Port{ std::string{ port } }
            );
        }
        connected_ = true;
        HERMIT_LOG(info) << "Connect " << host << ":" << port;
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
            hermit::ThrowException
            (
                HttpStatusException{}
                << error_info::http::response::Status{ static_cast<int>(response.result_int()) }
                << error_info::http::response::Reason{ std::to_string(response.result_int()) }
            );
        }
    }

    Tcp::Response Tcp::PerformRequest(const Tcp::Request& request, bool ensure_success)
    {
        boost::beast::http::write(tcp_stream_, request, error_code_);
        if (error_code_)
        {
            hermit::ThrowException
            (
                HttpSendException{} << error_info::beast::ErrorCode{ error_code_ }
            );
        }

        boost::beast::flat_buffer buffer;
        boost::beast::http::response_parser<Body> parser;
        parser.body_limit(kMaxResponseBodySize);
        boost::beast::http::read(tcp_stream_, buffer, parser, error_code_);
        if (error_code_)
        {
            // Boost.Beast's payload_too_large error uses an error_category type
            // which is not derived from std::exception on some toolchains.
            // Keep transport errors in the project's exception hierarchy.
            hermit::ThrowException
            (
                HttpReceiveException{} << error_info::beast::ErrorCode{ error_code_ }
            );
        }
        const Response response{ parser.release() };

        if (ensure_success) EnsureSuccess(response);

        return response;
    }

    Tcp::StreamResponse Tcp::StreamRequest(const Tcp::Request& request, const StreamHandler& handler)
    {
        if (!handler) throw std::invalid_argument{ "HTTP stream handler is required" };
        boost::beast::http::write(tcp_stream_, request, error_code_);
        if (error_code_)
        {
            hermit::ThrowException(HttpSendException{} << error_info::beast::ErrorCode{ error_code_ });
        }
        boost::beast::flat_buffer buffer;
        boost::beast::http::response_parser<boost::beast::http::buffer_body> parser;
        parser.body_limit(kMaxResponseBodySize);
        boost::beast::http::read_header(tcp_stream_, buffer, parser, error_code_);
        if (error_code_)
        {
            hermit::ThrowException(HttpReceiveException{} << error_info::beast::ErrorCode{ error_code_ });
        }
        const auto status{ parser.get().result() };
        const unsigned version{ parser.get().version() };
        const std::string content_type{ parser.get()[boost::beast::http::field::content_type] };
        std::array<char, 16 * 1024> chunk{};
        while (!parser.is_done())
        {
            parser.get().body().data = chunk.data();
            parser.get().body().size = chunk.size();
            boost::beast::http::read_some(tcp_stream_, buffer, parser, error_code_);
            const std::size_t bytes_read{ chunk.size() - parser.get().body().size };
            if (bytes_read > 0 && !handler(std::string_view{ chunk.data(), bytes_read }))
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
                hermit::ThrowException(HttpReceiveException{} << error_info::beast::ErrorCode{ error_code_ });
            }
        }
        StreamResponse response{ status, version };
        if (!content_type.empty()) response.set(boost::beast::http::field::content_type, content_type);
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
