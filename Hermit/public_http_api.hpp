#ifndef HERMIT_PUBLIC_HTTP_API_HPP
#define HERMIT_PUBLIC_HTTP_API_HPP

#include "public_types.hpp"

namespace hermit::public_api
{
    void EnsureSuccess(const HttpResponseData& response, const std::vector<int>& accepted_status_codes = {});
    HttpRequestData MakeHttpRequestData(std::string_view host, std::string_view port,
        std::string_view target, std::string body, HttpTransportOptions options = {});
    void AddHttpHeaders(std::string_view headers_json, HttpRequestData& request);
}

#endif