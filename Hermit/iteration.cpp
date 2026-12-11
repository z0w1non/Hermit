#include <chrono>
#include <iostream>
#include <random>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <boost/nowide/args.hpp>

#include "builtin.hpp"
#include "command_line.hpp"
#include "config.hpp"
#include "filesystem.hpp"
#include "cu_generation_api.hpp"
#include "sb_runtime_api.hpp"
#include "sd_runtime_api.hpp"
#include "sd_tcp_api.hpp"
#include "llm_tcp_api.hpp"
#include "log.hpp"
#include "lru.hpp"
#include "platform/platform_process_adapter.hpp"
#include "public_http_adapter.hpp"
#include "runtime.hpp"

namespace hermit
{
    static bool IsLlmBackend(CommandMode mode)
    {
        return mode == CommandMode::kTg || mode == CommandMode::kKc || mode == CommandMode::kLmStudio
            || mode == CommandMode::kLlamaCpp || mode == CommandMode::kVllm || mode == CommandMode::kOllama;
    }

    static void GenerateAndOutputImpl(const Config& cfg, const filesystem::FileWriter* writer,
        const Tcp::RequestExecutor* tcp_executor, const public_api::HttpExecutor* http_executor,
        const filesystem::FileReader* reader)
    {
        if (IsLlmBackend(cfg.command_mode))
        {
            const std::string prompt{ filesystem::PromptFromStringOrFilePath(cfg.llm.prompt, cfg.llm.prompt_file, cfg) };
            if (cfg.llm.mode == LlmMode::kCompletions && writer)
            {
                if (http_executor)
                {
                    llm::CompletionsAndWriteFile(cfg, prompt, cfg.ctx, *writer, *http_executor);
                }
                else if (tcp_executor)
                {
                    llm::CompletionsAndWriteFile(cfg, prompt, cfg.ctx, *writer, *tcp_executor);
                }
                else
                {
                    llm::CompletionsAndWriteFile(cfg, prompt, cfg.ctx, *writer);
                }
            }
            else if (cfg.llm.mode == LlmMode::kCompletions)
            {
                llm::CompletionsAndWriteFile(cfg, prompt, cfg.ctx);
            }
            else if (cfg.llm.mode == LlmMode::kChatCompletions && writer)
            {
                if (http_executor)
                {
                    llm::ChatCompletionsAndWriteFile(cfg, prompt, cfg.ctx, *writer, *http_executor, *reader);
                }
                else if (tcp_executor)
                {
                    llm::ChatCompletionsAndWriteFile(cfg, prompt, cfg.ctx, *writer, *tcp_executor, *reader);
                }
                else
                {
                    llm::ChatCompletionsAndWriteFile(cfg, prompt, cfg.ctx, *writer);
                }
            }
            else if (cfg.llm.mode == LlmMode::kChatCompletions)
            {
                llm::ChatCompletionsAndWriteFile(cfg, prompt, cfg.ctx);
            }
        }
        else if (cfg.command_mode == CommandMode::kSd)
        {
            const std::string prompt_string{ ExpandMacro(filesystem::PromptFromStringOrFilePath(cfg.stable_diffusion.common.prompt, cfg.stable_diffusion.prompt_file, cfg), cfg, cfg.ctx) };
            const std::string negative_prompt_string{ ExpandMacro(filesystem::PromptFromStringOrFilePath(cfg.stable_diffusion.common.negative_prompt, cfg.stable_diffusion.negative_prompt_file, cfg), cfg, cfg.ctx) };
            const std::string image{ http_executor
                ? sd::SendRequest(cfg, prompt_string, negative_prompt_string, *http_executor, *reader)
                : tcp_executor ? sd::SendRequest(cfg, prompt_string, negative_prompt_string, *tcp_executor, *reader)
                : sd::SendRequest(cfg, prompt_string, negative_prompt_string) };
            if (writer)
            {
                filesystem::WriteFile(cfg, image, cfg.stable_diffusion.output_file, std::ios::binary, *writer);
            }
            else
            {
                filesystem::WriteFile(cfg, image, cfg.stable_diffusion.output_file, std::ios::binary);
            }
        }
        else if (cfg.command_mode == CommandMode::kSb)
        {
            const std::string voice{ cfg.sb.audio_path.empty()
                ? [&]()
                {
                    const std::string text{ ExpandMacro(filesystem::PromptFromStringOrFilePath(cfg.sb.text, cfg.sb.text_file, cfg), cfg, cfg.ctx) };
                    return http_executor ? sb::SendRequest(cfg, text, *http_executor)
                        : tcp_executor ? sb::SendRequest(cfg, text, *tcp_executor) : sb::SendRequest(cfg, text);
                }()
                : http_executor ? sb::GetAudio(cfg, cfg.sb.audio_path, *http_executor)
                : tcp_executor ? sb::GetAudio(cfg, cfg.sb.audio_path, *tcp_executor) : sb::GetAudio(cfg, cfg.sb.audio_path) };
            if (writer)
            {
                filesystem::WriteFile(cfg, voice, cfg.sb.output_file, std::ios::binary, *writer);
            }
            else
            {
                filesystem::WriteFile(cfg, voice, cfg.sb.output_file, std::ios::binary);
            }
        }
        else if (cfg.command_mode == CommandMode::kCu)
        {
            const std::string prompt{ ExpandMacro(filesystem::PromptFromStringOrFilePath(cfg.cu.prompt, cfg.cu.prompt_file, cfg), cfg, cfg.ctx) };
            if (writer)
            {
                const public_api::BinaryStorage storage{ [&cfg, writer](std::string_view path, std::string_view data)
                {
                    filesystem::WriteFile(cfg, data, path, std::ios::binary, *writer);
                } };
                if (http_executor)
                {
                    cu::SendRequest(cfg, prompt, *http_executor, storage);
                }
                else if (tcp_executor)
                {
                    cu::SendRequest(cfg, prompt, *tcp_executor, storage);
                }
                else
                {
                    cu::SendRequest(cfg, prompt, storage);
                }
            }
            else
            {
                cu::SendRequest(cfg, prompt);
            }
        }
    }

    void GenerateAndOutput(const Config& cfg)
    {
        GenerateAndOutputImpl(cfg, nullptr, nullptr, nullptr, nullptr);
    }

    void GenerateAndOutput(const Config& cfg, const filesystem::FileWriter& writer)
    {
        GenerateAndOutputImpl(cfg, &writer, nullptr, nullptr, nullptr);
    }

    void GenerateAndOutput(const Config& cfg, const filesystem::FileWriter& writer,
        const public_api::HttpExecutor& executor, const filesystem::FileReader& reader)
    {
        GenerateAndOutputImpl(cfg, &writer, nullptr, &executor, &reader);
    }

    void GenerateAndOutput(const Config& cfg, const filesystem::FileWriter& writer,
        const Tcp::RequestExecutor& executor, const filesystem::FileReader& reader)
    {
        GenerateAndOutputImpl(cfg, &writer, &executor, nullptr, &reader);
    }

    void SetSeed(Config& cfg)
    {
        if (cfg.text_generation.seed)
        {
            cfg.tg.common.seed = *cfg.text_generation.seed;
            cfg.kc.common.sampler_seed = *cfg.text_generation.seed;
            cfg.stable_diffusion.common.seed = *cfg.text_generation.seed;
            return;
        }
        if (cfg.seed == -1)
        {
            static thread_local std::mt19937 generator{ std::random_device{}() };
            cfg.tg.common.seed
                = cfg.kc.common.sampler_seed
                = cfg.stable_diffusion.common.seed
                = std::uniform_int_distribution<int>{ 1, 999999 }(generator);
        }
        else
        {
            cfg.tg.common.seed
                = cfg.kc.common.sampler_seed
                = cfg.stable_diffusion.common.seed
                = cfg.seed;
        }
    }

    static std::string ResolveProcessExecutablePath(const Config& cfg)
    {
        const std::filesystem::path configured_path{ cfg.proc.server_executable_file };
        if (configured_path.is_absolute() || !configured_path.has_parent_path()) return cfg.proc.server_executable_file;

        std::filesystem::path resolved_path{ filesystem::StringToPathByConfig(cfg.proc.server_executable_file, cfg) };
        if (resolved_path.is_relative()) resolved_path = std::filesystem::absolute(resolved_path);
        return resolved_path.string();
    }

    void LaunchProcess(const Config& cfg)
    {
        LaunchProcess(cfg, [](std::string_view executable_file, const std::vector<std::string>& arguments)
        {
            CreateProcessAsync(executable_file, arguments);
        });
    }

    void LaunchProcess(const Config& cfg, const ProcessLauncher& launcher)
    {
        if (!cfg.proc.server_executable_file.empty())
        {
            const std::vector<std::string> arguments{ command_line::SplitCommandLineArgs(cfg.proc.server_arguments) };
            CreateProcessAsync(ResolveProcessExecutablePath(cfg), arguments, launcher);
            if (!WaitForPort(cfg.proc.server_host, cfg.proc.server_port, cfg.proc.server_max_retries, cfg.proc.server_wait_ms))
            {
                HERMIT_LOG(warning) << "Connection timed out waiting for server response.";
            }
        }
    }

    void TerminateProcess(const Config& cfg)
    {
        if (!cfg.proc.server_executable_file.empty())
        {
            if (TerminateProcess(cfg, [](const std::filesystem::path& executable_file_path)
                {
                    return platform::TerminateProcessByPath(executable_file_path);
                }) == 0)
            {
                HERMIT_LOG(warning) << "Failed to terminate process by executable file path (" << cfg.proc.server_executable_file << ").";
            }
        }
    }

    std::size_t TerminateProcess(const Config& cfg, const ProcessTerminator& terminator)
    {
        if (cfg.proc.server_executable_file.empty()) return 0;
        return terminator(ResolveProcessExecutablePath(cfg));
    }

    void Iterate(Config& cfg)
    {
        if (cfg.command_mode == CommandMode::kKc && cfg.llm.backend_name == "koboldcpp"
            && !cfg.kc.common.max_context_length_explicit)
        {
            Tcp transport;
            const public_api::HttpExecutor executor{ public_api::MakeHttpExecutor(
                [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request)
                {
                    transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                    return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).PerformRequest(request, false);
                }) };
            cfg.kc.common.max_context_length = llm::GetKcMaxContextLength(cfg, executor);
        }

        if (IsLlmBackend(cfg.command_mode))
        {
            cfg.lru_cache.FromFile(cfg);
        }

        for (int iteration_count{}; cfg.number_iterations == -1 || iteration_count < cfg.number_iterations; iteration_count += 1)
        {
            SetSeed(cfg);

            SetDynamicBuiltinVariables(cfg);
            cfg.ctx.set("N", std::to_string(iteration_count + 1));

            GenerateAndOutput(cfg);

            if (IsLlmBackend(cfg.command_mode))
            {
                cfg.lru_cache.ToFile(cfg);
            }
        }
    }

    int NowideMain(int argc, char** argv)
    {
        try
        {
            boost::nowide::args _(argc, argv);
            return ExceptionSafeMain(argc, argv);
        }
        catch (const std::exception& e)
        {
            std::cerr << "Initialization error: " << e.what() << '\n';
        }

        return -1;
    }
} // namespace Hermit


