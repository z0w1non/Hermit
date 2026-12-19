#ifndef HERMIT_TCP_HPP
#define HERMIT_TCP_HPP

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>

namespace hermit
{
    struct Tcp
    {
        static constexpr std::uint64_t kMaxResponseBodySize{ 128ULL * 1024ULL * 1024ULL };
        using Body = boost::beast::http::string_body;
        using Request = boost::beast::http::request<Body>;
        using Response = boost::beast::http::response<Body>;
        using RequestExecutor = std::function<Response(std::string_view, std::string_view, const Request&)>;
        using StreamHandler = std::function<bool(std::string_view)>;
        using StreamResponse = boost::beast::http::response<boost::beast::http::empty_body>;
        using StreamRequestExecutor = std::function<StreamResponse(std::string_view, std::string_view,
            const Request&, const StreamHandler&)>;
        static void EnsureSuccess(const Response& response);
        Tcp(); ~Tcp();
        Tcp(const Tcp&) = delete; Tcp& operator=(const Tcp&) = delete;
        Tcp(Tcp&&) = default; Tcp& operator=(Tcp&&) = default;
        void Connect(std::string_view host, std::string_view port, bool log_connection = true);
        void Close() noexcept;
        Response PerformRequest(const Request& request, bool ensure_success = true);
        StreamResponse StreamRequest(const Request& request, const StreamHandler& handler);
        template<typename Rep, typename Period> Tcp& expires_after(std::chrono::duration<Rep, Period> timeout)
        {
            if (timeout <= std::chrono::duration<Rep, Period>::zero())
            {
                deadline_.reset();
                tcp_stream_.expires_never();
            }
            else
            {
                deadline_ = std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(timeout);
                tcp_stream_.expires_at(*deadline_);
            }
            return *this;
        }
        static Request MakeRequest(boost::beast::http::verb method, std::string_view host, std::string_view target,
            std::optional<std::string_view> content_type = std::nullopt, std::optional<std::string_view> body = std::nullopt);
        static Request MakePostJsonRequest(std::string_view host, std::string_view target, std::string_view body);
        static Request MakeGetJsonRequest(std::string_view host, std::string_view target);
        template<typename Transport = Tcp, typename Duration1 = std::chrono::seconds, typename Duration2 = std::chrono::seconds> static Response SendHttpGet(std::string_view host, std::string_view port,
            std::string_view target, Duration1 connect_timeout, Duration2 request_timeout)
        {
            Transport transport; transport.expires_after(connect_timeout).Connect(host, port);
            Request request{ MakeRequest(boost::beast::http::verb::get, host, target) };
            return transport.expires_after(request_timeout).PerformRequest(request);
        }
        template<typename Transport, typename Duration1, typename Duration2> static Response SendHttpGet(Transport& transport,
            std::string_view host, std::string_view port, std::string_view target, Duration1 connect_timeout, Duration2 request_timeout)
        {
            transport.expires_after(connect_timeout).Connect(host, port);
            Request request{ MakeRequest(boost::beast::http::verb::get, host, target) };
            Response response{ transport.expires_after(request_timeout).PerformRequest(request) };
            EnsureSuccess(response);
            return response;
        }
    private:
        boost::beast::error_code error_code_;
        boost::asio::io_context ioc_;
        boost::beast::tcp_stream tcp_stream_{ ioc_ };
        std::optional<std::chrono::steady_clock::time_point> deadline_;
        bool connected_{};
        bool log_connection_{ true };
    };
}

#endif
