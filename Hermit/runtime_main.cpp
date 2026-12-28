#include <algorithm>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string_view>

#include <boost/nowide/iostream.hpp>
#include <nlohmann/json.hpp>

#include "builtin.hpp"
#include "command_line.hpp"
#include "cli/request_json_input_internal.hpp"
#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "generation_json_internal.hpp"
#include "cu_generation_api.hpp"
#include "cu_runtime_api.hpp"
#include "cu_websocket_api.hpp"
#include "sb_runtime_api.hpp"
#include "sd_runtime_api.hpp"
#include "sd_gradio_api.hpp"
#include "sd_tcp_api.hpp"
#include "llm_tcp_api.hpp"
#include "llm_http_api_internal.hpp"
#include "log.hpp"
#include "lru.hpp"
#include "public_http_adapter.hpp"
#include "http_headers_internal.hpp"
#include "public_websocket_adapter.hpp"
#include "runtime.hpp"
#include "runtime_kc_image_dispatch.hpp"
#include "runtime_llm_image_dispatch.hpp"
#include "runtime_output_internal.hpp"
#include "runtime_vllm_omni_video_dispatch.hpp"
#include "string_utils.hpp"
#include "stream_limit_internal.hpp"

namespace hermit
{
    namespace
    {
        void WriteOutput(std::string_view output)
        {
            runtime_internal::WriteStreamOutput(boost::nowide::cout, output);
        }

        void WriteOutputLine(std::string_view output, bool ensure_newline = false)
        {
            runtime_internal::WriteStreamOutput(boost::nowide::cout, output,
                !ensure_newline || !output.ends_with('\n'));
        }

        void WritePublicError(std::string_view category, std::string_view message) noexcept
        {
            try
            {
                boost::nowide::cerr << "Hermit: " << category << ": ";
                constexpr std::size_t max_message_length{ 4096 };
                const std::size_t length{ std::min(message.size(), max_message_length) };
                for (std::size_t index{}; index < length; ++index)
                {
                    const unsigned char ch{ static_cast<unsigned char>(message[index]) };
                    boost::nowide::cerr << ((ch < 0x20 || ch == 0x7f) ? ' ' : static_cast<char>(ch));
                }
                if (message.size() > max_message_length) boost::nowide::cerr << "...";
                boost::nowide::cerr << '\n' << std::flush;
            }
            catch (...) {}
        }

        std::string_view PublicErrorMessage(const boost::exception& exception)
        {
            if (const std::string* description{ boost::get_error_info<error_info::Description>(exception) })
            {
                return *description;
            }
            if (boost::get_error_info<error_info::Path>(exception))
            {
                return "Unable to open a required file.";
            }
            return "The command failed.";
        }
    }

    static int RunCommand(int argc, char** argv) noexcept
    {
        try
        {
            Config cfg;

            command_line::ParseResult result{};
            try
            {
                result = command_line::Parse(argc, argv, cfg);
            }
            catch (const boost::exception& exception)
            {
                const int* failure_status{ boost::get_error_info<error_info::FailureExitStatus>(exception) };
                if (failure_status != nullptr && *failure_status == 70)
                {
                    WritePublicError("internal error", "The command failed.");
                    return 70;
                }
                WritePublicError("usage error", "Invalid command-line or configuration value.");
                return 2;
            }
            catch (const std::bad_alloc&)
            {
                WritePublicError("internal error", "The command failed.");
                return 70;
            }
            catch (const std::exception&)
            {
                WritePublicError("usage error", "Invalid command-line or configuration value.");
                return 2;
            }
            catch (...)
            {
                WritePublicError("internal error", "The command failed.");
                return 70;
            }
            if (result == command_line::ParseResult::kHelp)
            {
                return 0;
            }
            else if (result == command_line::ParseResult::kProgramOptionsError)
            {
                return 2;
            }
            if (!cfg.llm.api_json_inspect.empty())
            {
                std::string inspection_output;
                try
                {
                    if (cfg.llm.api_json_inspect == "wire")
                    {
                        const auto reader = [](const std::filesystem::path& path, std::ios_base::openmode mode)
                        {
                            return filesystem::ReadFileToString(path, mode);
                        };
                        const auto request = cfg.command_mode == CommandMode::kCreateEmbeddings
                            ? llm::internal::BuildEmbeddingRequest(cfg)
                            : cfg.command_mode == CommandMode::kTokenize
                                ? llm::internal::BuildTokenizeRequest(cfg)
                            : cfg.command_mode == CommandMode::kDetokenize
                                ? llm::internal::BuildDetokenizeRequest(cfg)
                            : cfg.command_mode == CommandMode::kManageOllamaModel
                                ? llm::internal::BuildOllamaModelActionRequest(cfg)
                            : cfg.command_mode == CommandMode::kManageLmStudioModel
                                ? llm::internal::BuildLmStudioModelActionRequest(cfg)
                            : cfg.command_mode == CommandMode::kManageLlamaCppModel
                                ? llm::internal::BuildLlamaCppModelActionRequest(cfg)
                            : cfg.command_mode == CommandMode::kRequestLlmApi || cfg.command_mode == CommandMode::kStreamLlmApi
                                ? llm::internal::BuildApiRequestData(cfg, reader)
                                : throw std::invalid_argument{ "Wire inspection is unavailable for this operation" };
                        nlohmann::json summary = { { "scope", "wire" }, { "body_bytes", request.body.size() },
                            { "header_count", request.headers.size() },
                            { "authenticated", public_api::internal::HasAuthenticationHeader(request) } };
                        // Expose only fixed option names, never arbitrary values or variable names.
                        nlohmann::json origins = nlohmann::json::object();
                        for (const auto& [name, source] : cfg.explicit_option_origins)
                        {
                            if (name == "model" || name == "request-json" || name == "request-json-file"
                                || name == "request-merge-patch" || name == "request-set"
                                || name == "embedding-options" || name == "embedding-input" || name == "prompt"
                                || name == "tokenize-json" || name == "token-ids" || name == "tokenize-target"
                                || name == "detokenize-target" || name == "model-action-json"
                                || name == "temperature" || name == "max-tokens" || name == "top-p")
                                origins[name] = source;
                        }
                        if (!origins.contains("model") && !cfg.llm.model.empty()) origins["model"] = "configured";
                        if (!cfg.llm.api_options.empty())
                            origins["request_body"] = command_line::detail::RequestJsonSource(cfg);
                        summary["explicit_options"] = std::move(origins);
                        const bool model_action{ cfg.command_mode == CommandMode::kManageOllamaModel
                            || cfg.command_mode == CommandMode::kManageLmStudioModel
                            || cfg.command_mode == CommandMode::kManageLlamaCppModel };
                        if ((request.content_type == "application/json" || !cfg.llm.api_options.empty() || model_action)
                            && !request.body.empty())
                        {
                            const auto body = nlohmann::json::parse(request.body);
                            summary["body_type"] = body.type_name();
                            if (body.is_structured()) summary["members"] = body.size();
                            if (body.is_object())
                            {
                                // Only report types of fixed fields. Unknown keys and values may be sensitive.
                                auto fields = nlohmann::json::object();
                                for (const char* name : { "model", "input", "content", "prompt", "dimensions",
                                    "encoding_format", "truncate", "keep_alive", "user", "messages",
                                    "temperature", "top_p", "max_tokens", "stream", "response_format",
                                    "tokens", "with_pieces", "add_special", "parse_special", "add_special_tokens", "return_token_strs",
                                    "source", "destination", "instance_id", "job_id", "sidecars" })
                                {
                                    if (body.contains(name)) fields[name] = body.at(name).type_name();
                                }
                                summary["known_field_types"] = std::move(fields);
                                auto field_sources = nlohmann::json::object();
                                const auto input_json = nlohmann::json::parse(
                                    cfg.llm.api_options.empty() ? "{}" : cfg.llm.api_options);
                                for (const auto& [field, option] : { std::pair{ "model", "model" },
                                    { "prompt", "prompt" }, { "input", "prompt" }, { "content", "prompt" },
                                    { "temperature", "temperature" }, { "top_p", "top-p" },
                                    { "max_tokens", "max-tokens" }, { "max_completion_tokens", "max-tokens" },
                                    { "max_output_tokens", "max-tokens" } })
                                {
                                    if (!body.contains(field)) continue;
                                    const auto found{ std::find_if(cfg.explicit_option_origins.begin(),
                                        cfg.explicit_option_origins.end(), [option](const auto& entry) { return entry.first == option; }) };
                                    if (found != cfg.explicit_option_origins.end()) field_sources[field] = found->second;
                                    else if (input_json.is_object() && input_json.contains(field))
                                        field_sources[field] = "request-json";
                                }
                                summary["field_sources"] = std::move(field_sources);
                            }
                        }
                        inspection_output = summary.dump() + "\n";
                    }
                    else if (cfg.llm.api_json_inspect == "sources")
                        inspection_output = command_line::detail::InspectGenerationSources(cfg) + "\n";
                    else inspection_output = command_line::detail::InspectRequestJson(cfg) + "\n";
                }
                catch (const boost::exception&)
                {
                    WritePublicError("usage error", "Unable to inspect the request.");
                    return 2;
                }
                catch (const std::exception&)
                {
                    WritePublicError("usage error", "Invalid request inspection mode or JSON input.");
                    return 2;
                }
                WriteOutput(inspection_output);
                return 0;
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
                || cfg.command_mode == CommandMode::kGetVllmResponse || cfg.command_mode == CommandMode::kCancelVllmResponse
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
                || cfg.command_mode == CommandMode::kResumeLlamaCppStream || cfg.command_mode == CommandMode::kStreamLlamaCppTaskEvents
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
                || cfg.command_mode == CommandMode::kListLlamaCppTools
                || cfg.command_mode == CommandMode::kCallLlamaCppTool
                || cfg.command_mode == CommandMode::kLlamaCppStorageSettings
                || cfg.command_mode == CommandMode::kGetLlamaCppTaskOutput
                || cfg.command_mode == CommandMode::kStopLlamaCppTask
                || cfg.command_mode == CommandMode::kCreateLlamaCppTask
                || cfg.command_mode == CommandMode::kStreamLlamaCppTaskEvents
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
                        runtime_internal::WriteStreamOutput(boost::nowide::cout, output, true);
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
                        runtime_internal::WriteStreamOutput(boost::nowide::cout, output, true);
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
                const public_api::HttpExecutor executor{ public_api::MakeTimedHttpExecutor(
                    [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request,
                        const public_api::HttpTransportOptions& options)
                    {
                        const auto connect_timeout{ options.connect_timeout.count() > 0 ? options.connect_timeout
                            : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::seconds{ cfg.timeout_connect }) };
                        const auto request_timeout{ options.request_timeout.count() > 0 ? options.request_timeout
                            : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::seconds{ cfg.timeout_request }) };
                        transport.expires_after(connect_timeout).Connect(host, port);
                        return transport.expires_after(request_timeout).PerformRequest(request, false);
                    }) };
                const public_api::HttpStreamExecutor stream_executor{ public_api::MakeTimedHttpStreamExecutor(
                    [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request,
                        const Tcp::StreamHandler& handler, const public_api::HttpTransportOptions& options)
                    {
                        const auto connect_timeout{ options.connect_timeout.count() > 0 ? options.connect_timeout
                            : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::seconds{ cfg.timeout_connect }) };
                        const auto request_timeout{ options.request_timeout.count() > 0 ? options.request_timeout
                            : std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::seconds{ cfg.timeout_request }) };
                        transport.expires_after(connect_timeout).Connect(host, port);
                        return transport.expires_after(request_timeout).StreamRequest(request, handler);
                    }) };
                if (cfg.command_mode == CommandMode::kGradioSdApi)
                {
                    const public_api::WebsocketMessageHandler writer{ [](const public_api::WebsocketMessage& message)
                    {
                        const std::string output{ public_api::FormatWebsocketMessageForOutput(message) };
                        runtime_internal::WriteStreamOutput(boost::nowide::cout, output, true);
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
                        WriteOutput(chunk);
                        return true;
                    } };
                    llm::StreamKcGeneration(cfg, stream_executor, writer);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kStreamVllmCohereChat)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        WriteOutput(chunk);
                        return true;
                    } };
                    llm::StreamVllmCohereChat(cfg, stream_executor, writer);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kStreamLlmApi)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        WriteOutput(chunk);
                        return true;
                    } };
                    llm::StreamApiRequest(cfg, stream_executor, writer);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kLlmApiWebSocketHandshake)
                {
                    llm::PerformApiWebsocketHandshake(cfg, public_api::MakeWebsocketHandshakeExecutor());
                    WriteOutput("WebSocket handshake completed\n");
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kLlmApiWebSocket)
                {
                    const public_api::WebsocketMessageHandler writer{ [](const public_api::WebsocketMessage& message)
                    {
                        const std::string output{ public_api::FormatWebsocketMessageForOutput(message) };
                        runtime_internal::WriteStreamOutput(boost::nowide::cout, output, true);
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
                        WriteOutput(response.body);
                    }
                    else
                    {
                        WriteOutputLine(response.body);
                    }
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kStreamSdApi)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        WriteOutput(chunk);
                        return true;
                    } };
                    sd::StreamApiRequest(cfg, stream_executor, writer);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateSbEditorSynthesis)
                {
                    const public_api::HttpResponseData response{ llm::MakeApiRequest(cfg, executor) };
                    SetDynamicBuiltinVariables(cfg);
                    filesystem::WriteFile(cfg, response.body, cfg.sb.output_file, std::ios::binary);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kRequestLlmApi)
                {
                    const public_api::HttpResponseData response{ llm::MakeApiRequest(cfg, executor) };
                    if (response.is_binary)
                    {
                        WriteOutput(response.body);
                    }
                    else
                    {
                        WriteOutputLine(response.body);
                    }
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCallKcMcp)
                {
                    const public_api::HttpResponseData response{ llm::CallKcMcp(cfg, executor) };
                    WriteOutputLine(response.body);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kPredictLlamaCppVertexAi)
                {
                    const std::string response{ llm::PredictLlamaCppVertexAi(cfg, executor, {}, {}) };
                    const nlohmann::json predictions = nlohmann::json::parse(response);
                    const bool failed{ std::any_of(predictions.at("predictions").begin(), predictions.at("predictions").end(),
                        [](const nlohmann::json& prediction) { return prediction.is_object() && prediction.contains("error"); }) };
                    WriteOutput(response);
                    WriteOutput("\n");
                    return failed ? 1 : 0;
                }
                if (cfg.command_mode == CommandMode::kCreateOpenAiResponse || cfg.command_mode == CommandMode::kCreateOllamaResponse
                    || cfg.command_mode == CommandMode::kGetVllmResponse
                    || cfg.command_mode == CommandMode::kCreateLmStudioChat
                    || cfg.command_mode == CommandMode::kCreateVllmTokenGeneration
                    || cfg.command_mode == CommandMode::kCreateOllamaChat
                    || cfg.command_mode == CommandMode::kCreateOllamaGenerate
                    || cfg.command_mode == CommandMode::kCreateAnthropicMessages)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        WriteOutput(chunk);
                        return true;
                    } };
                    const std::string response{ cfg.command_mode == CommandMode::kGetVllmResponse
                        ? llm::GetVllmResponse(cfg, executor, stream_executor, writer)
                        : cfg.command_mode == CommandMode::kCreateLmStudioChat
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
                    if (!response.empty()) WriteOutputLine(response);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateLlamaCppCompletion)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        WriteOutput(chunk);
                        return true;
                    } };
                    const std::string response{ llm::CreateLlamaCppCompletion(cfg, executor, stream_executor, writer) };
                    if (!response.empty()) WriteOutputLine(response);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateLlamaCppInfill)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        WriteOutput(chunk);
                        return true;
                    } };
                    const std::string response{ llm::CreateLlamaCppInfill(cfg, executor, stream_executor, writer) };
                    if (!response.empty()) WriteOutputLine(response);
                    return 0;
                }
                if (runtime_internal::DispatchLlmImageCommand(cfg, executor, stream_executor)) return 0;
                if (runtime_internal::DispatchVllmOmniVideoCommand(cfg, executor)) return 0;
                if (runtime_internal::DispatchKcImageCommand(cfg, executor)) return 0;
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
                        const std::string audio{ string_utils::Base64Decode(result.at("audio_data").get_ref<const std::string&>()) };
                        filesystem::WriteFile(cfg, audio, output_path, std::ios::binary);
                        result.erase("audio_data");
                        result["output_file"] = output_path;
                    }
                    WriteOutput(results.dump(2));
                    WriteOutput("\n");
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
                        WriteOutput(chunk);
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
                        WriteOutput(chunk);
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
                    const nlohmann::json options = llm::internal::ParseGenerationJson(
                        cfg.llm.api_options.empty() ? "{}" : cfg.llm.api_options);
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
                    WriteOutputLine(response, true);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kListKcSpeakers)
                {
                    const std::string response{ llm::ListKcSpeakers(cfg, executor) };
                    WriteOutputLine(response, true);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kListVllmOmniVoices)
                {
                    const std::string response{ llm::ListVllmOmniVoices(cfg, executor) };
                    WriteOutputLine(response, true);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kUploadVllmOmniVoice)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    const std::string response{ llm::UploadVllmOmniVoice(cfg, executor, reader) };
                    WriteOutputLine(response, true);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kDeleteVllmOmniVoice)
                {
                    const std::string response{ llm::DeleteVllmOmniVoice(cfg, executor) };
                    WriteOutputLine(response, true);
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
                    WriteOutputLine(response, true);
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
                            WriteOutput(chunk);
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
                            WriteOutputLine(response, true);
                        }
                        else if (cfg.command_mode == CommandMode::kTranscribeKcAudio)
                        {
                            const std::string response{ llm::TranscribeKcAudio(cfg, executor, reader) };
                            WriteOutputLine(response, true);
                        }
                        else if (cfg.command_mode == CommandMode::kTranscribeKcMusic)
                        {
                            const std::string response{ llm::TranscribeKcMusic(cfg, executor, reader) };
                            WriteOutputLine(response, true);
                        }
                        else if (cfg.command_mode == CommandMode::kTranscribeOllamaAudio
                            || cfg.command_mode == CommandMode::kTranslateOllamaAudio)
                        {
                            const bool streamed{ cfg.command_mode == CommandMode::kTranslateOllamaAudio
                                ? llm::TranslateOllamaAudio(cfg, executor, stream_executor, reader, writer)
                                : llm::TranscribeOllamaAudio(cfg, executor, stream_executor, reader, writer) };
                            if (!streamed && (!wrote_output || last_character != '\n'))
                                WriteOutput("\n");
                        }
                        else if (cfg.command_mode == CommandMode::kTranscribeVllmAudio)
                        {
                            const bool streamed{ llm::TranscribeVllmAudio(cfg, executor, stream_executor, reader, writer) };
                            if (!streamed && (!wrote_output || last_character != '\n')) WriteOutput("\n");
                        }
                        else
                        {
                            const bool streamed{ llm::TranslateVllmAudio(cfg, executor, stream_executor, reader, writer) };
                            if (!streamed && (!wrote_output || last_character != '\n')) WriteOutput("\n");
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
                        WriteOutput(chunk);
                        return static_cast<bool>(boost::nowide::cout);
                    } };
                    const public_api::WebsocketSessionExecutor websocket_executor{ public_api::MakeWebsocketSessionExecutor() };
                    if (cfg.command_mode == CommandMode::kTranscribeVllmRealtime)
                        llm::TranscribeVllmRealtime(cfg, websocket_executor, reader, writer);
                    else
                        llm::TranscribeLlamaCppRealtime(cfg, websocket_executor, reader, writer);
                    WriteOutput("\n");
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kStreamLlamaCppTaskEvents)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk) { WriteOutput(chunk); return true; } };
                    llm::StreamLlamaCppTaskEvents(cfg, stream_executor, writer);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kResumeLlamaCppStream)
                {
                    const public_api::HttpStreamHandler writer{ [](std::string_view chunk)
                    {
                        WriteOutput(chunk);
                        return true;
                    } };
                    llm::ResumeLlamaCppStream(cfg, stream_executor, writer);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kLookupLlamaCppStreams)
                {
                    WriteOutputLine(llm::LookupLlamaCppStreams(cfg, executor));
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
                    WriteOutputLine(response);
                    return 0;
                }
                if (cfg.command_mode == CommandMode::kCreateOllamaBlob)
                {
                    const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
                    {
                        return filesystem::ReadFileToString(path, mode);
                    } };
                    WriteOutputLine(llm::CreateOllamaBlob(cfg, executor, reader));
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
                    : cfg.command_mode == CommandMode::kCallLlamaCppTool ? llm::CallLlamaCppTool(cfg, executor)
                    : cfg.command_mode == CommandMode::kListLlamaCppTools ? llm::ListLlamaCppTools(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetLlamaCppSlots ? llm::GetLlamaCppSlots(cfg, executor)
                    : cfg.command_mode == CommandMode::kLlamaCppStorageSettings ? llm::LlamaCppStorageSettings(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetLlamaCppTaskOutput ? llm::GetLlamaCppTaskOutput(cfg, executor)
                    : cfg.command_mode == CommandMode::kStopLlamaCppTask ? llm::StopLlamaCppTask(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateLlamaCppTask ? llm::CreateLlamaCppTask(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetLlamaCppMetrics ? llm::GetLlamaCppMetrics(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetLlamaCppProperties ? llm::GetLlamaCppProperties(cfg, executor)
                    : cfg.command_mode == CommandMode::kManageLlamaCppSlot ? llm::ManageLlamaCppSlot(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateLlamaCppApplyTemplate ? llm::CreateLlamaCppApplyTemplate(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateLmStudioChat ? llm::CreateLmstudioChat(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateOllamaChat ? llm::CreateOllamaChat(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateOllamaGenerate ? llm::CreateOllamaGenerate(cfg, executor)
                    : cfg.command_mode == CommandMode::kCreateOpenAiResponse ? llm::CreateOpenAiResponse(cfg, executor)
                    : cfg.command_mode == CommandMode::kGetVllmResponse ? llm::GetVllmResponse(cfg, executor)
                    : cfg.command_mode == CommandMode::kCancelVllmResponse ? llm::CancelVllmResponse(cfg, executor)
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
                    : (cfg.command_mode == CommandMode::kCheckKcGeneration || cfg.command_mode == CommandMode::kAbortKcGeneration
                        || cfg.command_mode == CommandMode::kGetKcLogprobs) ? llm::ManageKcGeneration(cfg, executor)
                    : throw std::logic_error{ "Unhandled HTTP command mode" } };
                if ((cfg.command_mode == CommandMode::kManageComfyuiApi && cu::ApiReturnsBinary(cfg.cu))
                    || (cfg.command_mode == CommandMode::kManageSdApi && cfg.stable_diffusion.api_action == "sysinfo-download"))
                {
                    WriteOutput(response);
                }
                else
                {
                    WriteOutputLine(response);
                }
                return 0;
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
            const int exit_status{ [&exception]
            {
                if (const int* status{ boost::get_error_info<error_info::FailureExitStatus>(exception) }) return *status;
                return 70;
            }() };
            WritePublicError(exit_status == 1 ? "runtime error" : "internal error", PublicErrorMessage(exception));
            return exit_status;
        }
        catch (const internal::StreamLimitException&)
        {
            WritePublicError("runtime error", "Stream event exceeds the 16 MiB limit.");
            return 1;
        }
        catch (const std::exception&)
        {
            WritePublicError("internal error", "The command failed.");
            return 70;
        }
        catch (...)
        {
            WritePublicError("internal error", "The command failed.");
            return 70;
        }

        return 0;
    }

    int ExceptionSafeMain(int argc, char** argv) noexcept
    {
        const int status{ RunCommand(argc, argv) };
        if (status != 0) return status;
        try
        {
            // Check buffered output from commands that write directly to stdout as well.
            runtime_internal::WriteStreamOutput(boost::nowide::cout, {});
            return 0;
        }
        catch (...)
        {
            WritePublicError("runtime error", "Unable to write standard output.");
            return 1;
        }
    }
}
