#include <chrono>
#include <iostream>
#include <random>

#include <boost/exception/diagnostic_information.hpp>
#include <boost/nowide/args.hpp>
#include <boost/nowide/iostream.hpp>

#include "builtin.hpp"
#include "command_line.hpp"
#include "config.hpp"
#include "filesystem.hpp"
#include "generation.hpp"
#include "llm.hpp"
#include "log.hpp"
#include "lru.hpp"
#include "png.hpp"
#include "public_http_adapter.hpp"
#include "public_websocket_adapter.hpp"
#include "runtime.hpp"

namespace hermit
{
    static bool is_llm_backend(CommandMode mode)
    {
        return mode == CommandMode::kTg || mode == CommandMode::kKc || mode == CommandMode::kLmStudio
            || mode == CommandMode::kLlamaCpp || mode == CommandMode::kVllm || mode == CommandMode::kOllama;
    }

    static void generate_and_output_impl(const Config& cfg, const filesystem::FileWriter* writer,
        const Tcp::RequestExecutor* tcp_executor, const public_api::HttpExecutor* HttpExecutor,
        const filesystem::FileReader* reader)
    {
        if (is_llm_backend(cfg.command_mode))
        {
            const std::string prompt{ filesystem::PromptFromStringOrFilePath(cfg.llm.prompt, cfg.llm.prompt_file, cfg) };
            if (cfg.llm.mode == LlmMode::kCompletions && writer)
            {
                if (HttpExecutor)
                {
                    llm::CompletionsAndWriteFile(cfg, prompt, cfg.ctx, *writer, *HttpExecutor);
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
                if (HttpExecutor)
                {
                    llm::ChatCompletionsAndWriteFile(cfg, prompt, cfg.ctx, *writer, *HttpExecutor, *reader);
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
            const std::string prompt_string{ ExpandMacro(filesystem::PromptFromStringOrFilePath(cfg.sd.common.prompt, cfg.sd.prompt_file, cfg), cfg, cfg.ctx) };
            const std::string negative_prompt_string{ ExpandMacro(filesystem::PromptFromStringOrFilePath(cfg.sd.common.negative_prompt, cfg.sd.negative_prompt_file, cfg), cfg, cfg.ctx) };
            const std::string image{ HttpExecutor
                ? sd::SendRequest(cfg, prompt_string, negative_prompt_string, *HttpExecutor, *reader)
                : tcp_executor ? sd::SendRequest(cfg, prompt_string, negative_prompt_string, *tcp_executor, *reader)
                : sd::SendRequest(cfg, prompt_string, negative_prompt_string) };
            if (writer)
            {
                filesystem::WriteFile(cfg, image, cfg.sd.output_file, std::ios::binary, *writer);
            }
            else
            {
                filesystem::WriteFile(cfg, image, cfg.sd.output_file, std::ios::binary);
            }
        }
        else if (cfg.command_mode == CommandMode::kSb)
        {
            const std::string text{ ExpandMacro(filesystem::PromptFromStringOrFilePath(cfg.sb.text, cfg.sb.text_file, cfg), cfg, cfg.ctx) };
            const std::string voice{ HttpExecutor
                ? sb::SendRequest(cfg, text, *HttpExecutor)
                : tcp_executor ? sb::SendRequest(cfg, text, *tcp_executor)
                : sb::SendRequest(cfg, text) };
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
                if (HttpExecutor)
                {
                    cu::SendRequest(cfg, prompt, *HttpExecutor, storage);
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
        generate_and_output_impl(cfg, nullptr, nullptr, nullptr, nullptr);
    }

    void GenerateAndOutput(const Config& cfg, const filesystem::FileWriter& writer)
    {
        generate_and_output_impl(cfg, &writer, nullptr, nullptr, nullptr);
    }

    void GenerateAndOutput(const Config& cfg, const filesystem::FileWriter& writer,
        const public_api::HttpExecutor& executor, const filesystem::FileReader& reader)
    {
        generate_and_output_impl(cfg, &writer, nullptr, &executor, &reader);
    }

    void GenerateAndOutput(const Config& cfg, const filesystem::FileWriter& writer,
        const Tcp::RequestExecutor& executor, const filesystem::FileReader& reader)
    {
        generate_and_output_impl(cfg, &writer, &executor, nullptr, &reader);
    }

    void SetSeed(Config& cfg)
    {
        if (cfg.seed == -1)
        {
            static thread_local std::mt19937 generator{ std::random_device{}() };
            cfg.tg.common.seed
                = cfg.kc.common.sampler_seed
                = cfg.sd.common.seed
                = std::uniform_int_distribution<std::uint32_t>{}(generator);
        }
        else
        {
            cfg.tg.common.seed
                = cfg.kc.common.sampler_seed
                = cfg.sd.common.seed
                = cfg.seed;
        }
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
            CreateProcessAsync(cfg.proc.server_executable_file, arguments, launcher);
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
                    return TerminateProcessByPath(executable_file_path);
                }) == 0)
            {
                HERMIT_LOG(warning) << "Failed to terminate process by executable file path (" << cfg.proc.server_executable_file << ").";
            }
        }
    }

    std::size_t TerminateProcess(const Config& cfg, const ProcessTerminator& terminator)
    {
        if (cfg.proc.server_executable_file.empty()) return 0;
        return terminator(cfg.proc.server_executable_file);
    }

    void Iterate(Config& cfg)
    {
        if (is_llm_backend(cfg.command_mode))
        {
            cfg.lru_cache.FromFile(cfg);
        }

        for (int iteration_count{}; cfg.number_iterations == -1 || iteration_count < cfg.number_iterations; iteration_count += 1)
        {
            SetSeed(cfg);

            SetDynamicBuiltinVariables(cfg);
            cfg.ctx.set("N", std::to_string(iteration_count + 1));

            for (std::size_t phase_index{}; phase_index < cfg.phases.size(); ++phase_index)
            {
                SetPhaseVariables(cfg.phases, phase_index, cfg.ctx);
                GenerateAndOutput(cfg);
            }

            if (is_llm_backend(cfg.command_mode))
            {
                cfg.lru_cache.ToFile(cfg);
            }
        }
    }

    int ExceptionSafeMain(int argc, char** argv) noexcept
    {
        try
        {
            Config cfg;

            const command_line::ParseResult result{ command_line::Parse(argc, argv, cfg) };
            if (result == command_line::ParseResult::kHelp)
            {
                return 0;
            }
            else if (result == command_line::ParseResult::kProgramOptionsError)
            {
                return -1;
            }
            command_line::AfterParse(cfg);

            if (cfg.command_mode == CommandMode::kListModels || cfg.command_mode == CommandMode::kListRunningModels
                || cfg.command_mode == CommandMode::kGetOllamaVersion || cfg.command_mode == CommandMode::kManageComfyuiApi
                || cfg.command_mode == CommandMode::kManageSdApi || cfg.command_mode == CommandMode::kRequestSdApi
                || cfg.command_mode == CommandMode::kStreamSdApi
                || cfg.command_mode == CommandMode::kShowModel || cfg.command_mode == CommandMode::kManageOllamaModel
                || cfg.command_mode == CommandMode::kManageLmStudioModel || cfg.command_mode == CommandMode::kCreateLmStudioChat
                || cfg.command_mode == CommandMode::kCreateLmStudioResponse
                || cfg.command_mode == CommandMode::kCreateLmStudioDecision
                || cfg.command_mode == CommandMode::kCreateLmStudioMessages
                || cfg.command_mode == CommandMode::kCreateLmStudioSystemone
                || cfg.command_mode == CommandMode::kCreateVllmBatchChat
                || cfg.command_mode == CommandMode::kCreateTgModerations
                || cfg.command_mode == CommandMode::kCheckTgHealth
                || cfg.command_mode == CommandMode::kGetTgModelInfo
                || cfg.command_mode == CommandMode::kGetKcInfo
                || cfg.command_mode == CommandMode::kManageTgModel
                || cfg.command_mode == CommandMode::kStopTgGeneration
                || cfg.command_mode == CommandMode::kGetTgLogits
                || cfg.command_mode == CommandMode::kCreateTgChatPrompt
                || cfg.command_mode == CommandMode::kListTgLoras
                || cfg.command_mode == CommandMode::kManageTgLoras
                || cfg.command_mode == CommandMode::kRequestLlmApi || cfg.command_mode == CommandMode::kStreamLlmApi
                || cfg.command_mode == CommandMode::kLlmApiWebSocketHandshake
                || cfg.command_mode == CommandMode::kCreateEmbeddings
                || cfg.command_mode == CommandMode::kTokenize || cfg.command_mode == CommandMode::kDetokenize
                || cfg.command_mode == CommandMode::kConvertKcJsonToGrammar
                || cfg.command_mode == CommandMode::kStreamKcGeneration
                || cfg.command_mode == CommandMode::kCheckKcGeneration || cfg.command_mode == CommandMode::kAbortKcGeneration
                || cfg.command_mode == CommandMode::kGetKcLogprobs)
            {
                if (cfg.command_mode == CommandMode::kManageComfyuiApi && cfg.cu.api_action == "events")
                {
                    cu::ReceiveEvents(cfg);
                    return 0;
                }
                Tcp transport;
                const public_api::HttpExecutor executor{ public_api::MakeHttpExecutor(
                    [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request)
                    {
                        transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                        return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).PerformRequest(request);
                    }) };
                const public_api::HttpStreamExecutor stream_executor{ public_api::MakeHttpStreamExecutor(
                    [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request,
                        const Tcp::StreamHandler& handler)
                    {
                        transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                        return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).StreamRequest(request, handler);
                    }) };
                if (cfg.command_mode == CommandMode::kStreamKcGeneration)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                        boost::nowide::cout.flush();
                        return true;
                    } };
                    llm::StreamKcGeneration(cfg, stream_executor, writer);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kStreamLlmApi)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                        boost::nowide::cout.flush();
                        return true;
                    } };
                    llm::StreamApiRequest(cfg, stream_executor, writer);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kLlmApiWebSocketHandshake)
                {
                    llm::PerformApiWebsocketHandshake(cfg, public_api::MakeWebsocketHandshakeExecutor());
                    boost::nowide::cout << "WebSocket handshake completed\n" << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kRequestSdApi)
                {
                    const public_api::HttpResponseData response{ sd::MakeApiRequest(cfg, executor) };
                    if (response.is_binary)
                    {
                        boost::nowide::cout.write(response.body.data(), static_cast<std::streamsize>(response.body.size()));
                        boost::nowide::cout.flush();
                    }
                    else
                    {
                        boost::nowide::cout << response.body << '\n' << std::flush;
                    }
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kStreamSdApi)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                        boost::nowide::cout.flush();
                        return true;
                    } };
                    sd::StreamApiRequest(cfg, stream_executor, writer);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kRequestLlmApi)
                {
                    const public_api::HttpResponseData response{ llm::MakeApiRequest(cfg, executor) };
                    if (response.is_binary)
                    {
                        boost::nowide::cout.write(response.body.data(), static_cast<std::streamsize>(response.body.size()));
                        boost::nowide::cout.flush();
                    }
                    else
                    {
                        boost::nowide::cout << response.body << '\n' << std::flush;
                    }
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateLmStudioResponse || cfg.command_mode == CommandMode::kCreateLmStudioChat
                    || cfg.command_mode == CommandMode::kCreateLmStudioMessages)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                        boost::nowide::cout.flush();
                        return true;
                    } };
                    const std::string response{ cfg.command_mode == CommandMode::kCreateLmStudioChat
                        ? llm::CreateLmstudioChat(cfg, executor, stream_executor, writer)
                        : cfg.command_mode == CommandMode::kCreateLmStudioMessages
                            ? llm::CreateLmstudioMessages(cfg, executor, stream_executor, writer)
                            : llm::CreateLmstudioResponse(cfg, executor, stream_executor, writer) };
                    if (!response.empty()) boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                const std::string response{ cfg.command_mode == CommandMode::kListOpenAiModels ? llm::ListOpenaiModels(cfg, executor)
                    : cfg.command_mode == CommandMode::kListModels ? llm::ListModels(cfg, executor)
                    : cfg.command_mode == CommandMode::kListRunningModels ? llm::ListRunningModels(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetOllamaVersion ? llm::GetOllamaVersion(cfg, executor)
                    : cfg.command_mode == CommandMode::kShowModel ? llm::ShowModel(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageOllamaModel ? llm::ManageOllamaModel(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageLmStudioModel ? llm::ManageLmstudioModel(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateLmStudioChat ? llm::CreateLmstudioChat(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateLmStudioResponse ? llm::CreateLmstudioResponse(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateLmStudioDecision ? llm::CreateLmstudioDecision(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateLmStudioMessages ? llm::CreateLmstudioMessages(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateLmStudioSystemone ? llm::CreateLmstudioSystemOne(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateVllmBatchChat ? llm::CreateVllmBatchChat(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateTgModerations ? llm::CreateTgModerations(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateTgImageGeneration ? llm::CreateTgImageGeneration(cfg, executor)
                    : cfg.command_mode == CommandMode::kCheckTgHealth ? llm::CheckTgHealth(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetTgModelInfo ? llm::GetTgModelInfo(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetKcInfo ? llm::GetKcInfo(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageTgModel ? llm::ManageTgModel(cfg, executor)
                    : cfg.command_mode == CommandMode::kStopTgGeneration ? llm::StopTgGeneration(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetTgLogits ? llm::GetTgLogits(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateTgChatPrompt ? llm::CreateTgChatPrompt(cfg, executor)
                    : cfg.command_mode == CommandMode::kListTgLoras ? llm::ListTgLoras(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageTgLoras ? llm::ManageTgLoras(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageComfyuiApi ? cu::ManageApi(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageSdApi ? sd::ManageApi(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateEmbeddings ? llm::CreateEmbeddings(cfg, executor)
                    : cfg.command_mode == CommandMode::kTokenize ? (cfg.llm.backend_name == "tg"
                        ? llm::EncodeTgTokens(cfg, executor) : llm::Tokenize(cfg, executor))
                    : cfg.command_mode == CommandMode::kDetokenize ? (cfg.llm.backend_name == "tg"
                        ? llm::DecodeTgTokens(cfg, executor) : llm::Detokenize(cfg, executor))
                    : cfg.command_mode == CommandMode::kConvertKcJsonToGrammar ? llm::ConvertKcJsonToGrammar(cfg, executor)
                    : llm::ManageKcGeneration(cfg, executor) };
                if ((cfg.command_mode == CommandMode::kManageComfyuiApi && cu::ApiReturnsBinary(cfg.cu))
                    || (cfg.command_mode == CommandMode::kManageSdApi && cfg.sd.api_action == "sysinfo-download"))
                {
                    boost::nowide::cout.write(response.data(), static_cast<std::streamsize>(response.size()));
                    boost::nowide::cout.flush();
                }
                else
                {
                    boost::nowide::cout << response << '\n' << std::flush;
                }
                return 0;
            }

            if (cfg.command_mode == CommandMode::kExtractPngParameters)
            {
                const std::string parameters{ tEXt::ExtractParameters(filesystem::ReadBinaryFileToString(cfg.png.png_file, cfg)) };
                boost::nowide::cout << parameters << std::flush;
                return 0;
            }
            else if (cfg.command_mode == CommandMode::kCreateProcess)
            {
                LaunchProcess(cfg);
                return 0;
            }
            else if (cfg.command_mode == CommandMode::kTerminateProcess)
            {
                TerminateProcess(cfg);
                return 0;
            }

            if (is_llm_backend(cfg.command_mode))
            {
                llm::ReadParagraphsFile(cfg);
            }

            SetStaticBuiltinVariables(cfg);

            if (cfg.command_mode == CommandMode::kCu)
            {
                cu::UploadImages(cfg, cfg.ctx);
            }

            Iterate(cfg);
        }
        catch (const boost::exception& exception)
        {
            HERMIT_LOG(error) << boost::diagnostic_information(exception);
            return -1;
        }
        catch (const std::exception& exception)
        {
            HERMIT_LOG(error) << exception.what();
            return -1;
        }
        catch (...)
        {
            HERMIT_LOG(error) << "Unknown exception caught.";
            return -1;
        }

        return 0;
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


