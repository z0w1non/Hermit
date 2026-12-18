#ifndef HERMIT_CU_GENERATION_API_HPP
#define HERMIT_CU_GENERATION_API_HPP

#include <string>
#include <string_view>
#include <vector>

#include "cu_output_api.hpp"
#include "public_types.hpp"
#include "tcp.hpp"

namespace hermit
{
    struct Config;

    namespace cu
    {
        using HistoryClock = std::function<std::chrono::steady_clock::time_point()>;
        void SendRequest(const Config&, std::string_view);
        void SendRequest(const Config&, std::string_view, const Tcp::RequestExecutor&);
        void SendRequest(const Config&, std::string_view, const Tcp::RequestExecutor&, const public_api::BinaryStorage&);
        void SendRequest(const Config&, std::string_view, const public_api::HttpExecutor&);
        void SendRequest(const Config&, std::string_view, const public_api::HttpExecutor&, const public_api::BinaryStorage&);
        void SendRequest(const Config&, std::string_view, const public_api::BinaryStorage&);

        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config&, std::string_view);
        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config&, std::string_view, const Tcp::RequestExecutor&);
        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config&, std::string_view,
            const Tcp::RequestExecutor&, const WaitFunction&);
        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config&, std::string_view,
            const public_api::HttpExecutor&, const WaitFunction&);
        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config&, std::string_view,
            const public_api::HttpExecutor&, const WaitFunction&, const HistoryClock&);
        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config&, std::string_view,
            const public_api::HttpExecutor&);
    }
}

#endif
