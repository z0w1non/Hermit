#ifndef HERMIT_PUBLIC_HTTP_ADAPTER_HPP
#define HERMIT_PUBLIC_HTTP_ADAPTER_HPP

#include "public_http_api.hpp"
#include "tcp.hpp"

namespace hermit::public_api
{
    void AddHttpHeaders(std::string_view headers_json, Tcp::Request& request);
    HttpRequest MakeHttpRequest(Tcp::RequestExecutor executor);
    HttpExecutor MakeHttpExecutor(Tcp::RequestExecutor executor, HttpExecutor secure_executor = {});
    using TimedTcpExecutor = std::function<Tcp::Response(std::string_view, std::string_view,
        const Tcp::Request&, const HttpTransportOptions&)>;
    HttpExecutor MakeTimedHttpExecutor(TimedTcpExecutor executor, HttpExecutor secure_executor = {});
    using TimedTcpStreamExecutor = std::function<Tcp::StreamResponse(std::string_view, std::string_view,
        const Tcp::Request&, const Tcp::StreamHandler&, const HttpTransportOptions&)>;
    HttpStreamExecutor MakeHttpStreamExecutor(Tcp::StreamRequestExecutor executor,
        HttpStreamExecutor secure_executor = {});
    HttpStreamExecutor MakeTimedHttpStreamExecutor(TimedTcpStreamExecutor executor,
        HttpStreamExecutor secure_executor = {});
    Tcp::RequestExecutor MakeTcpExecutor(HttpExecutor executor);
}

#endif
