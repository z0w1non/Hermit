#ifndef HERMIT_PUBLIC_HTTP_ADAPTER_HPP
#define HERMIT_PUBLIC_HTTP_ADAPTER_HPP

#include "public_http_api.hpp"
#include "tcp.hpp"

namespace hermit::public_api
{
    void AddHttpHeaders(std::string_view headers_json, Tcp::Request& request);
    HttpRequest MakeHttpRequest(Tcp::RequestExecutor executor);
    HttpExecutor MakeHttpExecutor(Tcp::RequestExecutor executor, HttpExecutor secure_executor = {});
    HttpStreamExecutor MakeHttpStreamExecutor(Tcp::StreamRequestExecutor executor,
        HttpStreamExecutor secure_executor = {});
    Tcp::RequestExecutor MakeTcpExecutor(HttpExecutor executor);
}

#endif