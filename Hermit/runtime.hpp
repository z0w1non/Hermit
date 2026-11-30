#ifndef HERMIT_RUNTIME_HPP
#define HERMIT_RUNTIME_HPP

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "config.hpp"
#include "filesystem.hpp"
#include "public_http_adapter.hpp"
#include "tcp.hpp"

namespace hermit
{
    void SetPhaseVariables(const std::vector<std::string>& phases, std::size_t phase_index, Context& ctx);
    void SetStaticBuiltinVariables(Config& cfg);
    void SetDynamicBuiltinVariables(Config& cfg);
    void SetParagraphsToPhases(const std::vector<Item>& paragraphs, std::vector<std::string>& phases);
    std::string SanitizeAsFilename(std::string_view name);
    std::string_view LanguageIdentifierToExtension(std::string_view language_identifier);
    bool WaitForPort(const std::string& host, const std::string& port, unsigned int max_retries, unsigned int wait_ms);
    using PortConnector = std::function<bool()>;
    using PortConnectorFactory = std::function<PortConnector(std::string_view, std::string_view)>;
    using WaitCallback = std::function<void(unsigned int, unsigned int)>;
    bool WaitForPort(unsigned int max_retries, unsigned int wait_ms, const PortConnector& connector, const WaitCallback& wait);
    bool WaitForPort(std::string_view host, std::string_view port, unsigned int max_retries, unsigned int wait_ms, const PortConnectorFactory& connector_factory, const WaitCallback& wait);
    using ProcessLauncher = std::function<void(std::string_view, const std::vector<std::string>&)>;
    using ProcessTerminator = std::function<std::size_t(const std::filesystem::path&)>;
    void CreateProcessAsync(std::string_view excutable_file, const std::vector<std::string>& arguments);
    void CreateProcessAsync(std::string_view executable_file, const std::vector<std::string>& arguments, const ProcessLauncher& launcher);
    std::size_t TerminateProcessByPath(const std::filesystem::path& executable_file_path);
    void GenerateAndOutput(const Config& cfg);
    void GenerateAndOutput(const Config& cfg, const filesystem::FileWriter& writer);
    void GenerateAndOutput(const Config& cfg, const filesystem::FileWriter& writer, const public_api::HttpExecutor& executor, const filesystem::FileReader& reader);
    void GenerateAndOutput(const Config& cfg, const filesystem::FileWriter& writer, const Tcp::RequestExecutor& executor, const filesystem::FileReader& reader);
    void SetSeed(Config& cfg);
    void LaunchProcess(const Config& cfg);
    void LaunchProcess(const Config& cfg, const ProcessLauncher& launcher);
    void TerminateProcess(const Config& cfg);
    std::size_t TerminateProcess(const Config& cfg, const ProcessTerminator& terminator);
    void Iterate(Config& cfg);
    int ExceptionSafeMain(int argc, char** argv) noexcept;
    int NowideMain(int argc, char** argv);
}

#endif
