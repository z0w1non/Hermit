#include <string>

#include <boost/nowide/iostream.hpp>
#include <gtest/gtest.h>

#include "runtime.hpp"
#include "test_support.hpp"
#include "core/loopback_http_server.hpp"

TEST(runtime_dispatch, executes_raw_requests_for_supported_text_backends)
{
    for (const char* backend : { "ollama", "llama-cpp", "vllm" })
    {
        SCOPED_TRACE(backend);
        LoopbackHttpServer server{ [](const LoopbackHttpServer::Request& request)
        {
            EXPECT_EQ(request.method(), boost::beast::http::verb::get);
            EXPECT_EQ(request.target(), "/fixture");
            LoopbackHttpServer::Response response{ boost::beast::http::status::ok, 11 };
            response.set(boost::beast::http::field::content_type, "application/json");
            response.body() = R"({"ok":true})";
            return response;
        } };
        CommandLineArgs args{ "hermit", "backend-api", "request", "--backend", backend,
            "--backend-host", "127.0.0.1", "--backend-port", server.port(),
            "--http-method", "GET", "--http-path", "/fixture", "--config", "" };
        const ScopedOstreamRedirect output{ boost::nowide::cout };
        EXPECT_EQ(hermit::ExceptionSafeMain(args.argc(), args.argv()), 0);
        server.Finish();
        EXPECT_NE(output.str().find(R"({"ok":true})"), std::string::npos);
    }
}
