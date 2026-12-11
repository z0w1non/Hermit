#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <gtest/gtest.h>

#include "config.hpp"
#include "runtime.hpp"

TEST(process, injects_port_connection_retries_and_waits)
{
    unsigned int attempts{};
    std::vector<std::pair<unsigned int, unsigned int>> waits;
    EXPECT_TRUE(hermit::WaitForPort(4, 17,
        [&attempts]() { return ++attempts == 3; },
        [&waits](unsigned int retries, unsigned int delay_ms) { waits.emplace_back(retries, delay_ms); }));
    EXPECT_EQ(attempts, 3U);
    EXPECT_EQ(waits, (std::vector<std::pair<unsigned int, unsigned int>>{ { 0, 17 }, { 1, 17 } }));

    attempts = 0;
    waits.clear();
    EXPECT_FALSE(hermit::WaitForPort(2, 5,
        [&attempts]() { ++attempts; return false; },
        [&waits](unsigned int retries, unsigned int delay_ms) { waits.emplace_back(retries, delay_ms); }));
    EXPECT_EQ(attempts, 2U);
    EXPECT_EQ(waits, (std::vector<std::pair<unsigned int, unsigned int>>{ { 0, 5 }, { 1, 5 } }));

    bool resolver_invoked{};
    EXPECT_TRUE(hermit::WaitForPort("mock-host", "1234", 2, 8,
        [&resolver_invoked](std::string_view host, std::string_view port)
        {
            resolver_invoked = true;
            EXPECT_EQ(host, "mock-host");
            EXPECT_EQ(port, "1234");
            return [] { return true; };
        },
        [](unsigned int, unsigned int) {}));
    EXPECT_TRUE(resolver_invoked);
    EXPECT_THROW(hermit::WaitForPort("invalid-host", "1234", 2, 8,
        [](std::string_view, std::string_view) -> hermit::PortConnector { throw std::runtime_error{ "resolve failed" }; },
        [](unsigned int, unsigned int) {}), std::runtime_error);
}

TEST(process, injects_async_process_launcher_and_propagates_failure)
{
    const std::vector<std::string> arguments{ "--flag", "value" };
    bool invoked{};
    hermit::CreateProcessAsync("mock-tool", arguments,
        [&invoked](std::string_view executable, const std::vector<std::string>& actual_arguments)
        {
            invoked = true;
            EXPECT_EQ(executable, "mock-tool");
            EXPECT_EQ(actual_arguments, (std::vector<std::string>{ "--flag", "value" }));
        });
    EXPECT_TRUE(invoked);
    EXPECT_THROW(hermit::CreateProcessAsync("mock-tool", arguments,
        [](std::string_view, const std::vector<std::string>&) { throw std::runtime_error{ "launch failed" }; }), std::runtime_error);
}

TEST(process, create_process_injects_launcher_at_runtime_boundary)
{
    hermit::Config cfg;
    cfg.proc.server_executable_file = "mock-server";
    cfg.proc.server_arguments = "--flag value";
    cfg.proc.server_host = "127.0.0.1";
    cfg.proc.server_port = "0";
    cfg.proc.server_max_retries = 0;

    bool invoked{};
    EXPECT_NO_THROW(hermit::LaunchProcess(cfg,
        [&invoked](std::string_view executable_file, const std::vector<std::string>& arguments)
        {
            invoked = true;
            EXPECT_EQ(executable_file, "mock-server");
            EXPECT_EQ(arguments, (std::vector<std::string>{ "--flag", "value" }));
        }));

    EXPECT_TRUE(invoked);
    EXPECT_THROW(hermit::LaunchProcess(cfg,
        [](std::string_view, const std::vector<std::string>&) { throw std::runtime_error{ "runtime launch failed" }; }), std::runtime_error);

    cfg.base_path = (std::filesystem::current_path() / "process-executable-base").string();
    cfg.proc.server_executable_file = "tools/mock-server";
    const std::string expected_executable{
        std::filesystem::absolute(std::filesystem::path{ cfg.base_path } / "tools" / "mock-server").string() };
    hermit::LaunchProcess(cfg,
        [&expected_executable](std::string_view executable_file, const std::vector<std::string>&)
        {
            EXPECT_EQ(std::filesystem::path{ executable_file }.lexically_normal(),
                std::filesystem::path{ expected_executable }.lexically_normal());
        });
}

TEST(process, terminate_process_injects_runtime_terminator)
{
    hermit::Config cfg;
    cfg.proc.server_executable_file = "mock-server";
    bool invoked{};
    const std::size_t terminated_count{ hermit::TerminateProcess(cfg,
        [&invoked](const std::filesystem::path& executable_file_path)
        {
            invoked = true;
            EXPECT_EQ(executable_file_path, std::filesystem::path{ "mock-server" });
            return 2U;
        }) };

    EXPECT_TRUE(invoked);
    EXPECT_EQ(terminated_count, 2U);
    EXPECT_EQ(hermit::TerminateProcess(cfg,
        [](const std::filesystem::path&) { return 0U; }), 0U);

    cfg.base_path = (std::filesystem::current_path() / "process-executable-base").string();
    cfg.proc.server_executable_file = "tools/mock-server";
    const std::filesystem::path expected_executable{
        std::filesystem::absolute(std::filesystem::path{ cfg.base_path } / "tools" / "mock-server") };
    hermit::TerminateProcess(cfg,
        [&expected_executable](const std::filesystem::path& executable_file_path)
        {
            EXPECT_EQ(executable_file_path, expected_executable);
            return 1U;
        });
}
