#ifndef HERMIT_CU_OUTPUT_API_HPP
#define HERMIT_CU_OUTPUT_API_HPP

#include <chrono>
#include <functional>
#include <string>
#include <vector>

#include "public_types.hpp"
#include "tcp.hpp"

namespace hermit
{
    struct Config;

    namespace cu
    {
        struct GeneratedFileInfo
        {
            std::string filename;
            std::string subfolder;
            std::string type;
        };
        using WaitFunction = std::function<void(std::chrono::milliseconds)>;

        void WriteGeneratedFiles(const Config&, const std::vector<GeneratedFileInfo>&);
        void WriteGeneratedFiles(const Config&, const std::vector<GeneratedFileInfo>&, const Tcp::RequestExecutor&);
        void WriteGeneratedFiles(const Config&, const std::vector<GeneratedFileInfo>&,
            const Tcp::RequestExecutor&, const public_api::BinaryStorage&);
        void WriteGeneratedFiles(const Config&, const std::vector<GeneratedFileInfo>&, const public_api::HttpExecutor&);
        void WriteGeneratedFiles(const Config&, const std::vector<GeneratedFileInfo>&,
            const public_api::HttpExecutor&, const public_api::BinaryStorage&);
    }
}

#endif