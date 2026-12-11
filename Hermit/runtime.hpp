#ifndef HERMIT_RUNTIME_HPP
#define HERMIT_RUNTIME_HPP

#include <string>
#include <string_view>

#include "config.hpp"
#include "filesystem.hpp"
#include "public_http_adapter.hpp"
#include "tcp.hpp"

namespace hermit
{
    void SetStaticBuiltinVariables(Config& cfg);
    void SetDynamicBuiltinVariables(Config& cfg);
    std::string SanitizeAsFilename(std::string_view name);
    std::string_view LanguageIdentifierToExtension(std::string_view language_identifier);
    void GenerateAndOutput(const Config& cfg);
    void GenerateAndOutput(const Config& cfg, const filesystem::FileWriter& writer);
    void GenerateAndOutput(const Config& cfg, const filesystem::FileWriter& writer, const public_api::HttpExecutor& executor, const filesystem::FileReader& reader);
    void GenerateAndOutput(const Config& cfg, const filesystem::FileWriter& writer, const Tcp::RequestExecutor& executor, const filesystem::FileReader& reader);
    void SetSeed(Config& cfg);
    void Iterate(Config& cfg);
    int ExceptionSafeMain(int argc, char** argv) noexcept;
    int NowideMain(int argc, char** argv);
}

#endif
