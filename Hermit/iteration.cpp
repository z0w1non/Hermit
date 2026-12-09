#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstddef>
#include <iostream>
#include <random>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>

#include <boost/exception/diagnostic_information.hpp>
#include <boost/nowide/args.hpp>
#include <boost/nowide/fstream.hpp>
#include <boost/nowide/iostream.hpp>

#include "builtin.hpp"
#include "command_line.hpp"
#include "config.hpp"
#include "filesystem.hpp"
#include "generation.hpp"
#include "llm_tcp_api.hpp"
#include "llm_video_types.hpp"
#include "log.hpp"
#include "lru.hpp"
#include "png.hpp"
#include "platform/platform_process_adapter.hpp"
#include "public_http_adapter.hpp"
#include "public_websocket_adapter.hpp"
#include "runtime.hpp"
#include "string_utils.hpp"

namespace hermit
{
    static bool IsLlmBackend(CommandMode mode)
    {
        return mode == CommandMode::kTg || mode == CommandMode::kKc || mode == CommandMode::kLmStudio
            || mode == CommandMode::kLlamaCpp || mode == CommandMode::kVllm || mode == CommandMode::kOllama;
    }

    static std::string KcUpscaleOutputPath(std::string output_file, std::string_view extension,
        std::size_t image_index = 0U)
    {
        const std::size_t separator{ output_file.find_last_of("/\\") };
        const std::size_t dot{ output_file.find_last_of('.') };
        if (dot != std::string::npos && (separator == std::string::npos || dot > separator + 1U))
            output_file.erase(dot);
        if (image_index != 0U) output_file += "-" + std::to_string(image_index);
        output_file += extension;
        return output_file;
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
        if (IsLlmBackend(cfg.command_mode))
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

            if (IsLlmBackend(cfg.command_mode))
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

            if (cfg.command_mode == CommandMode::kListModels || cfg.command_mode == CommandMode::kGetOpenAiModel
                || cfg.command_mode == CommandMode::kListOpenAiModels
                || cfg.command_mode == CommandMode::kListRunningModels
                || cfg.command_mode == CommandMode::kGetOllamaVersion || cfg.command_mode == CommandMode::kGetOllamaUsage
                || cfg.command_mode == CommandMode::kGetOllamaBalance || cfg.command_mode == CommandMode::kSearchOllamaWeb
                || cfg.command_mode == CommandMode::kSearchKcWeb
                || cfg.command_mode == CommandMode::kGetOllamaCloudStatus
                || cfg.command_mode == CommandMode::kGetOllamaAccount || cfg.command_mode == CommandMode::kSignoutOllamaAccount
                || cfg.command_mode == CommandMode::kDisconnectOllamaAccount
                || cfg.command_mode == CommandMode::kCheckOllamaBlob || cfg.command_mode == CommandMode::kCreateOllamaBlob
                || cfg.command_mode == CommandMode::kListOllamaModelRecommendations
                || cfg.command_mode == CommandMode::kFetchOllamaWeb || cfg.command_mode == CommandMode::kManageComfyuiApi
                || cfg.command_mode == CommandMode::kManageSdApi || cfg.command_mode == CommandMode::kRequestSdApi
                || cfg.command_mode == CommandMode::kStreamSdApi
                || cfg.command_mode == CommandMode::kWebsocketSdApi
                || cfg.command_mode == CommandMode::kGradioSdApi
                || cfg.command_mode == CommandMode::kShowModel || cfg.command_mode == CommandMode::kManageOllamaModel
                || cfg.command_mode == CommandMode::kManageLmStudioModel || cfg.command_mode == CommandMode::kManageLlamaCppModel
                || cfg.command_mode == CommandMode::kDownloadLlamaCppModel || cfg.command_mode == CommandMode::kDeleteLlamaCppModel
                || cfg.command_mode == CommandMode::kCreateLmStudioChat
                || cfg.command_mode == CommandMode::kCreateOllamaChat
                || cfg.command_mode == CommandMode::kCreateOllamaGenerate
                || cfg.command_mode == CommandMode::kCreateOpenAiResponse
                || cfg.command_mode == CommandMode::kCreateOllamaResponse
                || cfg.command_mode == CommandMode::kCompactOllamaResponse
                || cfg.command_mode == CommandMode::kCreateLmStudioDecision
                || cfg.command_mode == CommandMode::kCreateVllmDecision
                || cfg.command_mode == CommandMode::kCreateAnthropicMessages
                || cfg.command_mode == CommandMode::kCountAnthropicMessageTokens
                || cfg.command_mode == CommandMode::kCountOpenAiResponseInputTokens
                || cfg.command_mode == CommandMode::kCountOpenAiChatCompletionInputTokens
                || cfg.command_mode == CommandMode::kCreateLmStudioSystemone
                || cfg.command_mode == CommandMode::kCreateOllamaSystemOne
                || cfg.command_mode == CommandMode::kCreateVllmSystemOne
                || cfg.command_mode == CommandMode::kCreateLlamaCppCompletion
                || cfg.command_mode == CommandMode::kCreateLlamaCppInfill
                || cfg.command_mode == CommandMode::kCreateLlamaCppSpeech
                || cfg.command_mode == CommandMode::kCreateLlamaCppTranscription
                || cfg.command_mode == CommandMode::kCreateOllamaSpeech
                || cfg.command_mode == CommandMode::kCreateVllmOmniSpeech
                || cfg.command_mode == CommandMode::kGenerateVllmOmniAudio
                || cfg.command_mode == CommandMode::kCreateVllmOmniSpeechBatch
                || cfg.command_mode == CommandMode::kCreateVllmOmniSpeechStream
                || cfg.command_mode == CommandMode::kCreateVllmOmniDuplexSession
                || cfg.command_mode == CommandMode::kRunVllmOmniOpenPiSession
                || cfg.command_mode == CommandMode::kCreateKcTts
                || cfg.command_mode == CommandMode::kCreateKcImageGeneration
                || cfg.command_mode == CommandMode::kCreateVllmOmniImageGeneration
                || cfg.command_mode == CommandMode::kSegmentVllmOmniImage
                || cfg.command_mode == CommandMode::kEditVllmOmniImage
                || cfg.command_mode == CommandMode::kCreateVllmOmniVideo
                || cfg.command_mode == CommandMode::kCreateSyncVllmOmniVideo
                || cfg.command_mode == CommandMode::kStreamVllmOmniVideo
                || cfg.command_mode == CommandMode::kStreamVllmOmniVideoOutput
                || cfg.command_mode == CommandMode::kSegmentVllmOmniVideo
                || cfg.command_mode == CommandMode::kEstimateVllmOmniVideoDepth
                || cfg.command_mode == CommandMode::kEstimateVllmOmniVideoBodies
                || cfg.command_mode == CommandMode::kListVllmOmniVideos
                || cfg.command_mode == CommandMode::kGetVllmOmniVideo
                || cfg.command_mode == CommandMode::kDownloadVllmOmniVideo
                || cfg.command_mode == CommandMode::kDeleteVllmOmniVideo
                || cfg.command_mode == CommandMode::kEditKcImage
                || cfg.command_mode == CommandMode::kInterrogateKcImage
                || cfg.command_mode == CommandMode::kGetKcImageProgress
                || cfg.command_mode == CommandMode::kGetKcImageResult
                || cfg.command_mode == CommandMode::kGetKcImageOptions
                || cfg.command_mode == CommandMode::kListKcImageLatentUpscaleModes
                || cfg.command_mode == CommandMode::kListKcImageModels
                || cfg.command_mode == CommandMode::kListKcImageUpscalers
                || cfg.command_mode == CommandMode::kListKcImageSamplers
                || cfg.command_mode == CommandMode::kListKcImageSchedulers
                || cfg.command_mode == CommandMode::kUpscaleKcImage
                || cfg.command_mode == CommandMode::kUpscaleKcImagesBatch
                || cfg.command_mode == CommandMode::kPrepareKcMusic
                || cfg.command_mode == CommandMode::kGenerateKcMusic
                || cfg.command_mode == CommandMode::kTranscribeKcMusic
                || cfg.command_mode == CommandMode::kTranscribeVllmAudio
                || cfg.command_mode == CommandMode::kTranslateVllmAudio
                || cfg.command_mode == CommandMode::kTranscribeTgAudio
                || cfg.command_mode == CommandMode::kTranscribeKcAudio
                || cfg.command_mode == CommandMode::kTranscribeOllamaAudio
                || cfg.command_mode == CommandMode::kTranslateOllamaAudio
                || cfg.command_mode == CommandMode::kPredictLlamaCppVertexAi
                || cfg.command_mode == CommandMode::kTranscribeLlamaCppRealtime
                || cfg.command_mode == CommandMode::kTranscribeVllmRealtime
                || cfg.command_mode == CommandMode::kListKcSpeakers
                || cfg.command_mode == CommandMode::kListVllmOmniVoices
                || cfg.command_mode == CommandMode::kUploadVllmOmniVoice
                || cfg.command_mode == CommandMode::kDeleteVllmOmniVoice
                || cfg.command_mode == CommandMode::kResumeLlamaCppStream
                || cfg.command_mode == CommandMode::kLookupLlamaCppStreams
                || cfg.command_mode == CommandMode::kCancelLlamaCppStream
                || cfg.command_mode == CommandMode::kCreateLlamaCppChatControl
                || cfg.command_mode == CommandMode::kCreateVllmBatchChat
                || cfg.command_mode == CommandMode::kCreateVllmRerank
                || cfg.command_mode == CommandMode::kCreateLlamaCppRerank
                || cfg.command_mode == CommandMode::kCreateVllmPooling
                || cfg.command_mode == CommandMode::kCreateVllmClassify
                || cfg.command_mode == CommandMode::kCreateVllmScore
                || cfg.command_mode == CommandMode::kCreateVllmGenerativeScore
                || cfg.command_mode == CommandMode::kCreateVllmRender
                || cfg.command_mode == CommandMode::kCreateVllmDerender
                || cfg.command_mode == CommandMode::kCreateVllmTokenGeneration
                || cfg.command_mode == CommandMode::kCreateVllmCohereChat
                || cfg.command_mode == CommandMode::kCreateVllmCohereEmbed
                || cfg.command_mode == CommandMode::kCreateTgModerations
                || cfg.command_mode == CommandMode::kCreateTgImageGeneration
                || cfg.command_mode == CommandMode::kCheckTgHealth
                || cfg.command_mode == CommandMode::kCheckVllmHealth
                || cfg.command_mode == CommandMode::kCheckLlamaCppHealth
                || cfg.command_mode == CommandMode::kCheckOllamaHealth
                || cfg.command_mode == CommandMode::kCheckKcHealth
                || cfg.command_mode == CommandMode::kExecuteVllmServerAction
                || cfg.command_mode == CommandMode::kGetTgModelInfo
                || cfg.command_mode == CommandMode::kGetTgBillingUsage
                || cfg.command_mode == CommandMode::kGetKcInfo
                || cfg.command_mode == CommandMode::kGetKcProperties
                || cfg.command_mode == CommandMode::kListKcAdminOptions
                || cfg.command_mode == CommandMode::kReloadKcConfig
                || cfg.command_mode == CommandMode::kManageKcAdminState
                || cfg.command_mode == CommandMode::kManageKcServerFeature
                || cfg.command_mode == CommandMode::kManageTgModel
                || cfg.command_mode == CommandMode::kStopTgGeneration
                || cfg.command_mode == CommandMode::kGetTgLogits
                || cfg.command_mode == CommandMode::kCreateTgChatPrompt
                || cfg.command_mode == CommandMode::kListTgLoras
                || cfg.command_mode == CommandMode::kManageTgLoras
                || cfg.command_mode == CommandMode::kListVllmLoras || cfg.command_mode == CommandMode::kManageVllmLora
                || cfg.command_mode == CommandMode::kListLlamaCppLoras || cfg.command_mode == CommandMode::kSetLlamaCppLoras
                || cfg.command_mode == CommandMode::kListKcImageLoras
                || cfg.command_mode == CommandMode::kGetLlamaCppSlots
                || cfg.command_mode == CommandMode::kGetLlamaCppMetrics
                || cfg.command_mode == CommandMode::kGetLlamaCppProperties
                || cfg.command_mode == CommandMode::kManageLlamaCppSlot
                || cfg.command_mode == CommandMode::kCreateLlamaCppApplyTemplate
                || cfg.command_mode == CommandMode::kRequestLlmApi || cfg.command_mode == CommandMode::kCallKcMcp
                || cfg.command_mode == CommandMode::kCreateSbEditorSynthesis
                || cfg.command_mode == CommandMode::kStreamLlmApi
                || cfg.command_mode == CommandMode::kStreamVllmCohereChat
                || cfg.command_mode == CommandMode::kLlmApiWebSocketHandshake || cfg.command_mode == CommandMode::kLlmApiWebSocket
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
                if (cfg.command_mode == CommandMode::kManageComfyuiApi && cfg.cu.api_action == "websocket")
                {
                    const public_api::WebsocketMessageHandler writer{ [](const public_api::WebsocketMessage& message)
                    {
                        const std::string output{ public_api::FormatWebsocketMessageForOutput(message) };
                        boost::nowide::cout.write(output.data(), static_cast<std::streamsize>(output.size()));
                        boost::nowide::cout << '\n' << std::flush;
                        return true;
                    } };
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    cu::PerformApiWebsocket(cfg, public_api::MakeWebsocketExecutor(), reader, writer);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kWebsocketSdApi)
                {
                    const public_api::WebsocketMessageHandler writer{ [](const public_api::WebsocketMessage& message)
                    {
                        const std::string output{ public_api::FormatWebsocketMessageForOutput(message) };
                        boost::nowide::cout.write(output.data(), static_cast<std::streamsize>(output.size()));
                        boost::nowide::cout << '\n' << std::flush;
                        return true;
                    } };
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    sd::PerformApiWebsocket(cfg, public_api::MakeWebsocketExecutor(), reader, writer);
                    return 0;
                }
                Tcp transport;
                const public_api::HttpExecutor executor{ public_api::MakeHttpExecutor(
                    [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request)
                    {
                        transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                        return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).PerformRequest(request, false);
                    }) };
                const public_api::HttpStreamExecutor stream_executor{ public_api::MakeHttpStreamExecutor(
                    [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request,
                        const Tcp::StreamHandler& handler)
                    {
                        transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                        return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).StreamRequest(request, handler);
                    }) };
                if (cfg.command_mode == CommandMode::kGradioSdApi)
                {
                    const public_api::WebsocketMessageHandler writer{ [](const public_api::WebsocketMessage& message)
                    {
                        const std::string output{ public_api::FormatWebsocketMessageForOutput(message) };
                        boost::nowide::cout.write(output.data(), static_cast<std::streamsize>(output.size()));
                        boost::nowide::cout << '\n' << std::flush;
                        return true;
                    } };
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const public_api::BinaryStorage storage{ [&cfg](std::string_view path, std::string_view data)
                    {
                        filesystem::WriteFile(cfg, data, path, std::ios::binary);
                    } };
                    sd::CallGradioApi(cfg, executor, public_api::MakeWebsocketSessionExecutor(), stream_executor,
                        writer, reader, storage);
                    return 0;
                }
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
                if (cfg.command_mode == CommandMode::kStreamVllmCohereChat)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                        boost::nowide::cout.flush();
                        return true;
                    } };
                    llm::StreamVllmCohereChat(cfg, stream_executor, writer);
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
                if (cfg.command_mode == CommandMode::kLlmApiWebSocket)
                {
                    const public_api::WebsocketMessageHandler writer{ [](const public_api::WebsocketMessage& message)
                    {
                        const std::string output{ public_api::FormatWebsocketMessageForOutput(message) };
                        boost::nowide::cout.write(output.data(), static_cast<std::streamsize>(output.size()));
                        boost::nowide::cout << '\n' << std::flush;
                        return true;
                    } };
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    llm::PerformApiWebsocket(cfg, public_api::MakeWebsocketExecutor(), reader, writer);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kRequestSdApi)
                {
                    const public_api::HttpResponseData response{ sd::MakeApiRequest(cfg, executor) };
                    if (cfg.stable_diffusion.api_show_response_headers)
                    {
                        for (const auto& [name, value] : response.headers)
                            boost::nowide::cerr << name << ": " << value << '\n';
                        boost::nowide::cerr.flush();
                    }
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
                if (cfg.command_mode == CommandMode::kCreateSbEditorSynthesis)
                {
                    const public_api::HttpResponseData response{ llm::MakeApiRequest(cfg, executor) };
                    filesystem::WriteFile(cfg, response.body, cfg.sb.output_file, std::ios::binary);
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
                if (cfg.command_mode == CommandMode::kCallKcMcp)
                {
                    const public_api::HttpResponseData response{ llm::CallKcMcp(cfg, executor) };
                    boost::nowide::cout << response.body << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kPredictLlamaCppVertexAi)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                        boost::nowide::cout.flush();
                        return true;
                    } };
                    const std::string response{ llm::PredictLlamaCppVertexAi(cfg, executor, stream_executor, writer) };
                    if (!response.empty()) boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateOpenAiResponse || cfg.command_mode == CommandMode::kCreateOllamaResponse
                    || cfg.command_mode == CommandMode::kCreateLmStudioChat
                    || cfg.command_mode == CommandMode::kCreateVllmTokenGeneration
                    || cfg.command_mode == CommandMode::kCreateOllamaChat
                    || cfg.command_mode == CommandMode::kCreateOllamaGenerate
                    || cfg.command_mode == CommandMode::kCreateAnthropicMessages)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                        boost::nowide::cout.flush();
                        return true;
                    } };
                    const std::string response{ cfg.command_mode == CommandMode::kCreateLmStudioChat
                        ? llm::CreateLmstudioChat(cfg, executor, stream_executor, writer)
                        : cfg.command_mode == CommandMode::kCreateVllmTokenGeneration
                            ? llm::CreateVllmTokenGeneration(cfg, executor, stream_executor, writer)
                        : cfg.command_mode == CommandMode::kCreateOllamaChat
                            ? llm::CreateOllamaChat(cfg, executor, stream_executor, writer)
                        : cfg.command_mode == CommandMode::kCreateOllamaGenerate
                            ? llm::CreateOllamaGenerate(cfg, executor, stream_executor, writer)
                        : cfg.command_mode == CommandMode::kCreateOllamaResponse
                            ? llm::CreateOllamaResponse(cfg, executor, stream_executor, writer)
                        : cfg.command_mode == CommandMode::kCreateAnthropicMessages
                            ? llm::CreateAnthropicMessages(cfg, executor, stream_executor, writer)
                            : llm::CreateOpenAiResponse(cfg, executor, stream_executor, writer) };
                    if (!response.empty()) boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateLlamaCppCompletion)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                        boost::nowide::cout.flush();
                        return true;
                    } };
                    const std::string response{ llm::CreateLlamaCppCompletion(cfg, executor, stream_executor, writer) };
                    if (!response.empty()) boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateLlamaCppInfill)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                        boost::nowide::cout.flush();
                        return true;
                    } };
                    const std::string response{ llm::CreateLlamaCppInfill(cfg, executor, stream_executor, writer) };
                    if (!response.empty()) boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateKcImageGeneration)
                {
                    const public_api::HttpResponseData response{ llm::CreateKcImageGeneration(cfg, executor) };
                    filesystem::WriteFile(cfg, response.body,
                        filesystem::ComplementExtension(cfg.llm.output_file, ".png"), std::ios::binary);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateVllmOmniImageGeneration)
                {
                    const std::vector<public_api::HttpResponseData> images{ llm::CreateVllmOmniImageGeneration(cfg, executor) };
                    std::filesystem::path output_base{ cfg.llm.output_file };
                    if (images.size() > 1U) output_base.replace_extension();
                    for (std::size_t index{}; index < images.size(); ++index)
                    {
                        std::string_view extension{ ".png" };
                        if (images[index].content_type == "application/zip") extension = ".zip";
                        else if (images[index].content_type == "image/jpeg") extension = ".jpg";
                        else if (images[index].content_type == "image/webp") extension = ".webp";
                        std::string output_path;
                        if (images.size() > 1U)
                        {
                            output_path = output_base.string() + "-" + std::to_string(index + 1U) + std::string{ extension };
                        }
                        else if (images[index].content_type == "application/zip")
                        {
                            std::filesystem::path archive_path{ cfg.llm.output_file };
                            archive_path.replace_extension(extension);
                            output_path = archive_path.string();
                        }
                        else
                        {
                            output_path = filesystem::ComplementExtension(cfg.llm.output_file, extension);
                        }
                        filesystem::WriteFile(cfg, images[index].body, output_path, std::ios::binary);
                    }
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kSegmentVllmOmniImage)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const std::string response{ llm::SegmentVllmOmniImage(cfg, executor, reader) };
                    if (!response.empty()) boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kEditKcImage)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const public_api::HttpResponseData response{ llm::EditKcImage(cfg, executor, reader) };
                    filesystem::WriteFile(cfg, response.body,
                        filesystem::ComplementExtension(cfg.llm.output_file, ".png"), std::ios::binary);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kEditVllmOmniImage)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                        boost::nowide::cout.flush();
                        return true;
                    } };
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const std::vector<public_api::HttpResponseData> images{
                        llm::EditVllmOmniImage(cfg, executor, stream_executor, reader, writer) };
                    std::filesystem::path output_base{ cfg.llm.output_file };
                    if (images.size() > 1U) output_base.replace_extension();
                    for (std::size_t index{}; index < images.size(); ++index)
                    {
                        const std::string_view extension{ images[index].content_type == "image/jpeg" ? ".jpg"
                            : images[index].content_type == "image/webp" ? ".webp" : ".png" };
                        const std::string output_path{ images.size() > 1U
                            ? output_base.string() + "-" + std::to_string(index + 1U) + std::string{ extension }
                            : filesystem::ComplementExtension(cfg.llm.output_file, extension) };
                        filesystem::WriteFile(cfg, images[index].body, output_path, std::ios::binary);
                    }
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kSegmentVllmOmniVideo)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const std::string response{ llm::SegmentVllmOmniVideo(cfg, executor, reader) };
                    boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kEstimateVllmOmniVideoDepth)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    llm::VllmOmniVideoDepthResult result{ llm::EstimateVllmOmniVideoDepth(cfg, executor, reader) };
                    const std::string video_path{ filesystem::ComplementExtension(cfg.llm.output_file, ".mp4") };
                    filesystem::WriteFile(cfg, result.video_data, video_path, std::ios::binary);
                    result.metadata["video_file"] = video_path;
                    if (!result.depth_data.empty())
                    {
                        const std::string depth_path{ filesystem::ComplementExtension(cfg.llm.output_file, ".npz") };
                        filesystem::WriteFile(cfg, result.depth_data, depth_path, std::ios::binary);
                        result.metadata["depth_file"] = depth_path;
                    }
                    boost::nowide::cout << result.metadata.dump() << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kEstimateVllmOmniVideoBodies)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    llm::VllmOmniVideoBodiesResult result{ llm::EstimateVllmOmniVideoBodies(cfg, executor, reader) };
                    if (!result.vertices_data.empty())
                    {
                        const std::string output_path{ filesystem::ComplementExtension(cfg.llm.output_file, ".npz") };
                        filesystem::WriteFile(cfg, result.vertices_data, output_path, std::ios::binary);
                        result.metadata["vertices_file"] = output_path;
                    }
                    boost::nowide::cout << result.metadata.dump() << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateVllmOmniVideo
                    || cfg.command_mode == CommandMode::kCreateSyncVllmOmniVideo
                    || cfg.command_mode == CommandMode::kStreamVllmOmniVideo
                    || cfg.command_mode == CommandMode::kStreamVllmOmniVideoOutput)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    if (cfg.command_mode == CommandMode::kStreamVllmOmniVideo)
                    {
                        const public_api::WebsocketSessionExecutor websocket_executor{ public_api::MakeWebsocketSessionExecutor() };
                        const public_api::HttpStreamHandler writer{ [](std::string_view event)
                        {
                            boost::nowide::cout << event << '\n' << std::flush;
                            return static_cast<bool>(boost::nowide::cout);
                        } };
                        llm::StreamVllmOmniVideo(cfg, websocket_executor, reader, writer);
                    }
                    else if (cfg.command_mode == CommandMode::kStreamVllmOmniVideoOutput)
                    {
                        const public_api::WebsocketSessionExecutor websocket_executor{ public_api::MakeWebsocketSessionExecutor() };
                        const filesystem::FileWriter file_writer{ [](const std::filesystem::path& path, const char* data,
                            std::size_t size, std::ios_base::openmode mode)
                        {
                            filesystem::CreateParentDirectories(path);
                            boost::nowide::ofstream file{ path, mode };
                            if (!file) throw std::runtime_error{ "could not open the video output file" };
                            file.write(data, static_cast<std::streamsize>(size));
                            if (!file) throw std::runtime_error{ "could not write the video output file" };
                        } };
                        const public_api::HttpStreamHandler event_writer{ [](std::string_view event)
                        {
                            boost::nowide::cout << event << '\n' << std::flush;
                            return static_cast<bool>(boost::nowide::cout);
                        } };
                        llm::StreamVllmOmniVideoOutput(cfg, websocket_executor, reader, file_writer, event_writer);
                    }
                    else if (cfg.command_mode == CommandMode::kCreateVllmOmniVideo)
                    {
                        const std::string response{ llm::CreateVllmOmniVideo(cfg, executor, reader) };
                        if (!response.empty()) boost::nowide::cout << response << '\n' << std::flush;
                    }
                    else
                    {
                        const public_api::HttpResponseData response{ llm::CreateSyncVllmOmniVideo(cfg, executor, reader) };
                        filesystem::WriteFile(cfg, response.body,
                            filesystem::ComplementExtension(cfg.llm.output_file, ".mp4"), std::ios::binary);
                    }
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kListVllmOmniVideos || cfg.command_mode == CommandMode::kGetVllmOmniVideo
                    || cfg.command_mode == CommandMode::kDeleteVllmOmniVideo)
                {
                    const std::string response{ cfg.command_mode == CommandMode::kListVllmOmniVideos
                        ? llm::ListVllmOmniVideos(cfg, executor)
                        : cfg.command_mode == CommandMode::kGetVllmOmniVideo
                            ? llm::GetVllmOmniVideo(cfg, executor) : llm::DeleteVllmOmniVideo(cfg, executor) };
                    if (!response.empty()) boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kDownloadVllmOmniVideo)
                {
                    const public_api::HttpResponseData response{ llm::DownloadVllmOmniVideo(cfg, executor) };
                    const std::string_view extension{ cfg.vllm_omni_video.content_variant == "lidar" ? ".npz" : ".mp4" };
                    filesystem::WriteFile(cfg, response.body,
                        filesystem::ComplementExtension(cfg.llm.output_file, extension), std::ios::binary);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kUpscaleKcImage)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const public_api::HttpResponseData response{ llm::UpscaleKcImage(cfg, executor, reader) };
                    std::string extension{ ".png" };
                    if (response.content_type == "image/jpeg") extension = ".jpg";
                    else if (response.content_type == "image/webp") extension = ".webp";
                    filesystem::WriteFile(cfg, response.body,
                        KcUpscaleOutputPath(cfg.llm.output_file, extension), std::ios::binary);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kUpscaleKcImagesBatch)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const std::vector<public_api::HttpResponseData> images{ llm::UpscaleKcImagesBatch(cfg, executor, reader) };
                    for (std::size_t index{}; index < images.size(); ++index)
                    {
                        std::string extension{ ".png" };
                        if (images[index].content_type == "image/jpeg") extension = ".jpg";
                        else if (images[index].content_type == "image/webp") extension = ".webp";
                        filesystem::WriteFile(cfg, images[index].body,
                            KcUpscaleOutputPath(cfg.llm.output_file, extension, index + 1U), std::ios::binary);
                    }
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kInterrogateKcImage)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const std::string response{ llm::InterrogateKcImage(cfg, executor, reader) };
                    if (!response.empty()) boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kGetKcImageProgress)
                {
                    const std::string response{ llm::GetKcImageProgress(cfg, executor) };
                    boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kGetKcImageResult)
                {
                    const std::string response{ llm::GetKcImageResult(cfg, executor) };
                    boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kGetKcImageOptions)
                {
                    const std::string response{ llm::GetKcImageOptions(cfg, executor) };
                    boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kListKcImageLatentUpscaleModes)
                {
                    const std::string response{ llm::ListKcImageLatentUpscaleModes(cfg, executor) };
                    boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kListKcImageUpscalers)
                {
                    const std::string response{ llm::ListKcImageUpscalers(cfg, executor) };
                    boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kListKcImageModels)
                {
                    const std::string response{ llm::ListKcImageModels(cfg, executor) };
                    boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kListKcImageSamplers)
                {
                    const std::string response{ llm::ListKcImageSamplers(cfg, executor) };
                    boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kListKcImageSchedulers)
                {
                    const std::string response{ llm::ListKcImageSchedulers(cfg, executor) };
                    boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateLlamaCppSpeech
                    || cfg.command_mode == CommandMode::kCreateOllamaSpeech
                    || cfg.command_mode == CommandMode::kCreateVllmOmniSpeech
                    || cfg.command_mode == CommandMode::kGenerateVllmOmniAudio
                    || cfg.command_mode == CommandMode::kCreateKcTts)
                {
                    public_api::HttpResponseData response;
                    if (cfg.command_mode == CommandMode::kCreateKcTts)
                    {
                        response = llm::CreateKcTts(cfg, executor);
                    }
                    else if (cfg.command_mode == CommandMode::kCreateOllamaSpeech)
                    {
                        response = llm::CreateOllamaSpeech(cfg, executor, stream_executor);
                    }
                    else if (cfg.command_mode == CommandMode::kCreateVllmOmniSpeech)
                    {
                        response = llm::CreateVllmOmniSpeech(cfg, executor, stream_executor);
                    }
                    else if (cfg.command_mode == CommandMode::kGenerateVllmOmniAudio)
                    {
                        response = llm::GenerateVllmOmniAudio(cfg, executor);
                    }
                    else if (cfg.llm.api_path == "/tts")
                    {
                        const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                        {
                            return filesystem::ReadFileToString(path, mode);
                        } };
                        response = llm::CreateLlamaCppTts(cfg, executor, stream_executor, reader);
                    }
                    else
                    {
                        response = llm::CreateLlamaCppSpeech(cfg, executor, stream_executor);
                    }
                    std::string normalized_content_type{ response.content_type };
                    std::transform(normalized_content_type.begin(), normalized_content_type.end(), normalized_content_type.begin(),
                        [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
                    const std::string_view extension{ normalized_content_type.starts_with("audio/pcm") ? ".pcm"
                        : normalized_content_type.starts_with("audio/mpeg") ? ".mp3"
                        : normalized_content_type.starts_with("audio/flac") ? ".flac"
                        : normalized_content_type.starts_with("audio/ogg") || normalized_content_type.starts_with("audio/opus") ? ".opus" : ".wav" };
                    filesystem::WriteFile(cfg, response.body, filesystem::ComplementExtension(cfg.llm.output_file, extension), std::ios::binary);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateVllmOmniSpeechBatch)
                {
                    nlohmann::json results = nlohmann::json::parse(llm::CreateVllmOmniSpeechBatch(cfg, executor));
                    std::filesystem::path output_base{ cfg.llm.output_file };
                    output_base.replace_extension();
                    std::size_t failed{};
                    for (std::size_t index{}; index < results.at("results").size(); ++index)
                    {
                        nlohmann::json& result{ results["results"][index] };
                        if (result.at("status") == "error")
                        {
                            ++failed;
                            continue;
                        }
                        const std::string media_type{ result.at("media_type").get<std::string>() };
                        const std::string_view extension{ media_type == "audio/mpeg" ? ".mp3"
                            : media_type == "audio/flac" || media_type == "audio/x-flac" ? ".flac"
                            : media_type == "audio/pcm" ? ".pcm"
                            : media_type == "audio/opus" || media_type == "audio/ogg" ? ".opus" : ".wav" };
                        std::string suffix{ std::to_string(index + 1U) };
                        suffix.insert(0, 4U - std::min<std::size_t>(4U, suffix.size()), '0');
                        const std::string output_path{ output_base.string() + "-" + suffix + std::string{ extension } };
                        const std::string audio{ string_utils::Base64Decode(result.at("audio_data").get<std::string>()) };
                        filesystem::WriteFile(cfg, audio, output_path, std::ios::binary);
                        result.erase("audio_data");
                        result["output_file"] = output_path;
                    }
                    boost::nowide::cout << results.dump(2) << '\n' << std::flush;
                    return failed == 0U ? 0 : 1;
                }
                if (cfg.command_mode == CommandMode::kRunVllmOmniOpenPiSession)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                        boost::nowide::cout.flush();
                        return static_cast<bool>(boost::nowide::cout);
                    } };
                    const public_api::WebsocketFrameSessionExecutor websocket_executor{ public_api::MakeWebsocketFrameSessionExecutor() };
                    llm::RunVllmOmniOpenPiSession(cfg, websocket_executor, reader, writer);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateVllmOmniDuplexSession)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                        boost::nowide::cout.flush();
                        return static_cast<bool>(boost::nowide::cout);
                    } };
                    const public_api::WebsocketSessionExecutor websocket_executor{ public_api::MakeWebsocketSessionExecutor() };
                    llm::RunVllmOmniDuplexSession(cfg, websocket_executor, reader, writer);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateVllmOmniSpeechStream)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const public_api::WebsocketSessionExecutor websocket_executor{ public_api::MakeWebsocketSessionExecutor() };
                    const std::vector<std::string> segments{ llm::CreateVllmOmniSpeechStream(cfg, websocket_executor, reader) };
                    const nlohmann::json options = cfg.llm.api_options.empty() ? nlohmann::json::object()
                        : nlohmann::json::parse(cfg.llm.api_options);
                    const std::string extension{ options.value("response_format", std::string{ "wav" }) == "pcm" ? ".pcm" : ".wav" };
                    const std::string output_path{ filesystem::ComplementExtension(cfg.llm.output_file, extension) };
                    const std::size_t extension_position{ output_path.find_last_of('.') };
                    for (std::size_t index{}; index < segments.size(); ++index)
                    {
                        std::string segment_path{ output_path };
                        if (segments.size() > 1U)
                        {
                            std::string suffix{ std::to_string(index + 1U) };
                            suffix.insert(0, 4U - std::min<std::size_t>(4U, suffix.size()), '0');
                            segment_path.insert(extension_position, "." + suffix);
                        }
                        filesystem::WriteFile(cfg, segments[index], segment_path, std::ios::binary);
                    }
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kPrepareKcMusic)
                {
                    const std::string response{ llm::PrepareKcMusic(cfg, executor) };
                    boost::nowide::cout << response << (response.ends_with('\n') ? "" : "\n") << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kListKcSpeakers)
                {
                    const std::string response{ llm::ListKcSpeakers(cfg, executor) };
                    boost::nowide::cout << response << (response.ends_with('\n') ? "" : "\n") << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kListVllmOmniVoices)
                {
                    const std::string response{ llm::ListVllmOmniVoices(cfg, executor) };
                    boost::nowide::cout << response << (response.ends_with('\n') ? "" : "\n") << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kUploadVllmOmniVoice)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const std::string response{ llm::UploadVllmOmniVoice(cfg, executor, reader) };
                    boost::nowide::cout << response << (response.ends_with('\n') ? "" : "\n") << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kDeleteVllmOmniVoice)
                {
                    const std::string response{ llm::DeleteVllmOmniVoice(cfg, executor) };
                    boost::nowide::cout << response << (response.ends_with('\n') ? "" : "\n") << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kGenerateKcMusic)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const public_api::HttpResponseData response{ llm::GenerateKcMusic(cfg, executor, reader) };
                    std::string content_type{ response.content_type };
                    std::transform(content_type.begin(), content_type.end(), content_type.begin(),
                        [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
                    const std::string_view extension{ content_type.starts_with("audio/mpeg") ? ".mp3" : ".wav" };
                    filesystem::WriteFile(cfg, response.body,
                        filesystem::ComplementExtension(cfg.llm.output_file, extension), std::ios::binary);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateLlamaCppTranscription)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const std::string response{ llm::CreateLlamaCppTranscription(cfg, executor, reader) };
                    boost::nowide::cout << response << (response.ends_with('\n') ? "" : "\n") << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kTranscribeVllmAudio
                    || cfg.command_mode == CommandMode::kTranslateVllmAudio
                    || cfg.command_mode == CommandMode::kTranscribeTgAudio
                    || cfg.command_mode == CommandMode::kTranscribeKcAudio
                    || cfg.command_mode == CommandMode::kTranscribeKcMusic
                    || cfg.command_mode == CommandMode::kTranscribeOllamaAudio
                    || cfg.command_mode == CommandMode::kTranslateOllamaAudio)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    if (cfg.command_mode == CommandMode::kTranscribeVllmAudio
                        || cfg.command_mode == CommandMode::kTranslateVllmAudio
                        || cfg.command_mode == CommandMode::kTranscribeTgAudio
                        || cfg.command_mode == CommandMode::kTranscribeKcAudio
                        || cfg.command_mode == CommandMode::kTranscribeKcMusic
                        || cfg.command_mode == CommandMode::kTranscribeOllamaAudio
                        || cfg.command_mode == CommandMode::kTranslateOllamaAudio)
                    {
                        char last_character{};
                        bool wrote_output{};
                        const public_api::HttpStreamHandler writer{ [&last_character, &wrote_output](std::string_view chunk)
                        {
                            boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                            boost::nowide::cout.flush();
                            if (!chunk.empty())
                            {
                                last_character = chunk.back();
                                wrote_output = true;
                            }
                            return static_cast<bool>(boost::nowide::cout);
                        } };
                        if (cfg.command_mode == CommandMode::kTranscribeTgAudio)
                        {
                            const std::string response{ llm::TranscribeTgAudio(cfg, executor, reader) };
                            boost::nowide::cout << response << (response.ends_with('\n') ? "" : "\n") << std::flush;
                        }
                        else if (cfg.command_mode == CommandMode::kTranscribeKcAudio)
                        {
                            const std::string response{ llm::TranscribeKcAudio(cfg, executor, reader) };
                            boost::nowide::cout << response << (response.ends_with('\n') ? "" : "\n") << std::flush;
                        }
                        else if (cfg.command_mode == CommandMode::kTranscribeKcMusic)
                        {
                            const std::string response{ llm::TranscribeKcMusic(cfg, executor, reader) };
                            boost::nowide::cout << response << (response.ends_with('\n') ? "" : "\n") << std::flush;
                        }
                        else if (cfg.command_mode == CommandMode::kTranscribeOllamaAudio
                            || cfg.command_mode == CommandMode::kTranslateOllamaAudio)
                        {
                            const bool streamed{ cfg.command_mode == CommandMode::kTranslateOllamaAudio
                                ? llm::TranslateOllamaAudio(cfg, executor, stream_executor, reader, writer)
                                : llm::TranscribeOllamaAudio(cfg, executor, stream_executor, reader, writer) };
                            if (!streamed && (!wrote_output || last_character != '\n'))
                                boost::nowide::cout << '\n' << std::flush;
                        }
                        else if (cfg.command_mode == CommandMode::kTranscribeVllmAudio)
                        {
                            const bool streamed{ llm::TranscribeVllmAudio(cfg, executor, stream_executor, reader, writer) };
                            if (!streamed && (!wrote_output || last_character != '\n')) boost::nowide::cout << '\n' << std::flush;
                        }
                        else
                        {
                            const bool streamed{ llm::TranslateVllmAudio(cfg, executor, stream_executor, reader, writer) };
                            if (!streamed && (!wrote_output || last_character != '\n')) boost::nowide::cout << '\n' << std::flush;
                        }
                    }
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kTranscribeLlamaCppRealtime
                    || cfg.command_mode == CommandMode::kTranscribeVllmRealtime)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                        boost::nowide::cout.flush();
                        return static_cast<bool>(boost::nowide::cout);
                    } };
                    const public_api::WebsocketSessionExecutor websocket_executor{ public_api::MakeWebsocketSessionExecutor() };
                    if (cfg.command_mode == CommandMode::kTranscribeVllmRealtime)
                        llm::TranscribeVllmRealtime(cfg, websocket_executor, reader, writer);
                    else
                        llm::TranscribeLlamaCppRealtime(cfg, websocket_executor, reader, writer);
                    boost::nowide::cout << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kResumeLlamaCppStream)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        boost::nowide::cout.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                        boost::nowide::cout.flush();
                        return true;
                    } };
                    llm::ResumeLlamaCppStream(cfg, stream_executor, writer);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kLookupLlamaCppStreams)
                {
                    boost::nowide::cout << llm::LookupLlamaCppStreams(cfg, executor) << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCancelLlamaCppStream)
                {
                    llm::CancelLlamaCppStream(cfg, executor);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateLlamaCppChatControl)
                {
                    const std::string response{ llm::ControlLlamaCppChatCompletion(cfg, executor) };
                    boost::nowide::cout << response << '\n' << std::flush;
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateOllamaBlob)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    boost::nowide::cout << llm::CreateOllamaBlob(cfg, executor, reader) << '\n' << std::flush;
                    return 0;
                }
                const std::string response{ cfg.command_mode == CommandMode::kGetOpenAiModel ? llm::GetOpenaiModel(cfg, executor)
                    : cfg.command_mode == CommandMode::kListOpenAiModels ? llm::ListOpenaiModels(cfg, executor)
                    : cfg.command_mode == CommandMode::kListModels ? llm::ListModels(cfg, executor)
                    : cfg.command_mode == CommandMode::kListRunningModels ? llm::ListRunningModels(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetOllamaVersion ? llm::GetOllamaVersion(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetOllamaUsage ? llm::GetOllamaUsage(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetOllamaBalance ? llm::GetOllamaBalance(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetOllamaCloudStatus ? llm::GetOllamaCloudStatus(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetOllamaAccount ? llm::GetOllamaAccount(cfg, executor)
                    : cfg.command_mode == CommandMode::kSignoutOllamaAccount ? llm::SignoutOllamaAccount(cfg, executor)
                    : cfg.command_mode == CommandMode::kDisconnectOllamaAccount ? llm::DisconnectOllamaAccount(cfg, executor)
                    : cfg.command_mode == CommandMode::kCheckOllamaBlob ? llm::CheckOllamaBlob(cfg, executor)
                    : cfg.command_mode == CommandMode::kListOllamaModelRecommendations ? llm::ListOllamaModelRecommendations(cfg, executor)
                    : cfg.command_mode == CommandMode::kSearchOllamaWeb ? llm::SearchOllamaWeb(cfg, executor)
                    : cfg.command_mode == CommandMode::kSearchKcWeb ? llm::SearchKcWeb(cfg, executor)
                    : cfg.command_mode == CommandMode::kFetchOllamaWeb ? llm::FetchOllamaWeb(cfg, executor)
                    : cfg.command_mode == CommandMode::kShowModel ? llm::ShowModel(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageOllamaModel ? llm::ManageOllamaModel(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageLmStudioModel ? llm::ManageLmstudioModel(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageLlamaCppModel ? llm::ManageLlamaCppModel(cfg, executor)
                    : cfg.command_mode == CommandMode::kDownloadLlamaCppModel ? llm::DownloadLlamaCppModel(cfg, executor)
                    : cfg.command_mode == CommandMode::kDeleteLlamaCppModel ? llm::DeleteLlamaCppModel(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetLlamaCppSlots ? llm::GetLlamaCppSlots(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetLlamaCppMetrics ? llm::GetLlamaCppMetrics(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetLlamaCppProperties ? llm::GetLlamaCppProperties(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageLlamaCppSlot ? llm::ManageLlamaCppSlot(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateLlamaCppApplyTemplate ? llm::CreateLlamaCppApplyTemplate(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateLmStudioChat ? llm::CreateLmstudioChat(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateOllamaChat ? llm::CreateOllamaChat(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateOllamaGenerate ? llm::CreateOllamaGenerate(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateOpenAiResponse ? llm::CreateOpenAiResponse(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateOllamaResponse ? llm::CreateOllamaResponse(cfg, executor)
                    : cfg.command_mode == CommandMode::kCompactOllamaResponse ? llm::CompactOllamaResponse(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateLmStudioDecision ? llm::CreateLmstudioDecision(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateVllmDecision ? llm::CreateVllmDecision(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateAnthropicMessages ? llm::CreateAnthropicMessages(cfg, executor)
                    : cfg.command_mode == CommandMode::kCountAnthropicMessageTokens ? llm::CountAnthropicMessageTokens(cfg, executor)
                    : cfg.command_mode == CommandMode::kCountOpenAiResponseInputTokens ? llm::CountOpenAiResponseInputTokens(cfg, executor)
                    : cfg.command_mode == CommandMode::kCountOpenAiChatCompletionInputTokens ? llm::CountOpenAiChatCompletionInputTokens(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateLmStudioSystemone ? llm::CreateLmstudioSystemOne(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateOllamaSystemOne ? llm::CreateOllamaSystemOne(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateVllmSystemOne ? llm::CreateVllmSystemOne(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateVllmBatchChat ? llm::CreateVllmBatchChat(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateVllmRerank ? llm::CreateVllmRerank(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateLlamaCppRerank ? llm::CreateLlamaCppRerank(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateVllmPooling ? llm::CreateVllmPooling(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateVllmClassify ? llm::CreateVllmClassify(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateVllmScore ? llm::CreateVllmScore(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateVllmGenerativeScore ? llm::CreateVllmGenerativeScore(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateVllmRender ? llm::CreateVllmRender(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateVllmDerender ? llm::CreateVllmDerender(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateVllmTokenGeneration ? llm::CreateVllmTokenGeneration(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateVllmCohereChat ? llm::CreateVllmCohereChat(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateVllmCohereEmbed ? llm::CreateVllmCohereEmbed(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateTgModerations ? llm::CreateTgModerations(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateTgImageGeneration ? llm::CreateTgImageGeneration(cfg, executor)
                    : cfg.command_mode == CommandMode::kCheckTgHealth ? llm::CheckTgHealth(cfg, executor)
                    : cfg.command_mode == CommandMode::kCheckVllmHealth ? llm::CheckVllmHealth(cfg, executor)
                    : cfg.command_mode == CommandMode::kCheckLlamaCppHealth ? llm::CheckLlamaCppHealth(cfg, executor)
                    : cfg.command_mode == CommandMode::kCheckOllamaHealth ? llm::CheckOllamaHealth(cfg, executor)
                    : cfg.command_mode == CommandMode::kCheckKcHealth ? llm::CheckKcHealth(cfg, executor)
                    : cfg.command_mode == CommandMode::kExecuteVllmServerAction ? llm::ExecuteVllmServerAction(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetTgModelInfo ? llm::GetTgModelInfo(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetTgBillingUsage ? llm::GetTgBillingUsage(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetKcInfo ? llm::GetKcInfo(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetKcProperties ? llm::GetKcProperties(cfg, executor)
                    : cfg.command_mode == CommandMode::kListKcAdminOptions ? llm::ListKcAdminOptions(cfg, executor)
                    : cfg.command_mode == CommandMode::kReloadKcConfig ? llm::ReloadKcConfig(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageKcAdminState ? llm::ManageKcAdminState(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageKcServerFeature ? llm::ManageKcServerFeature(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageTgModel ? llm::ManageTgModel(cfg, executor)
                    : cfg.command_mode == CommandMode::kStopTgGeneration ? llm::StopTgGeneration(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetTgLogits ? llm::GetTgLogits(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateTgChatPrompt ? llm::CreateTgChatPrompt(cfg, executor)
                    : cfg.command_mode == CommandMode::kListTgLoras ? llm::ListTgLoras(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageTgLoras ? llm::ManageTgLoras(cfg, executor)
                    : cfg.command_mode == CommandMode::kListVllmLoras ? llm::ListVllmLoras(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageVllmLora ? llm::ManageVllmLora(cfg, executor)
                    : cfg.command_mode == CommandMode::kListLlamaCppLoras ? llm::ListLlamaCppLoras(cfg, executor)
                    : cfg.command_mode == CommandMode::kSetLlamaCppLoras ? llm::SetLlamaCppLoras(cfg, executor)
                    : cfg.command_mode == CommandMode::kListKcImageLoras ? llm::ListKcImageLoras(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageComfyuiApi ? cu::ManageApi(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageSdApi ? sd::ManageApi(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateEmbeddings ? llm::CreateEmbeddings(cfg, executor)
                    : cfg.command_mode == CommandMode::kTokenize ? (cfg.llm.backend_name == "text-generation-webui"
                        ? llm::EncodeTgTokens(cfg, executor) : llm::Tokenize(cfg, executor))
                    : cfg.command_mode == CommandMode::kDetokenize ? (cfg.llm.backend_name == "text-generation-webui"
                        ? llm::DecodeTgTokens(cfg, executor) : llm::Detokenize(cfg, executor))
                    : cfg.command_mode == CommandMode::kConvertKcJsonToGrammar ? llm::ConvertKcJsonToGrammar(cfg, executor)
                    : llm::ManageKcGeneration(cfg, executor) };
                if ((cfg.command_mode == CommandMode::kManageComfyuiApi && cu::ApiReturnsBinary(cfg.cu))
                    || (cfg.command_mode == CommandMode::kManageSdApi && cfg.stable_diffusion.api_action == "sysinfo-download"))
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
                const std::string parameters{ png_text::ExtractParameters(filesystem::ReadBinaryFileToString(cfg.png.png_file, cfg)) };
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

            if (IsLlmBackend(cfg.command_mode))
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


