#include <array>
#include <stdexcept>

#include "operation_dispatch.hpp"
#include "config.hpp"
#include "llm_api.hpp"
#include "llm_video_types.hpp"
#include "string_utils.hpp"
#include <nlohmann/json.hpp>

namespace hermit::library_internal
{
    namespace
    {
        using Executor = const public_api::HttpExecutor&;
        using Simple = std::string (*)(const Config&, Executor);
        struct Operation
        {
            std::string_view name;
            std::string_view backend;
            Simple execute;
        };

        constexpr std::array operations{
            Operation{ "rerank", "vllm", llm::CreateVllmRerank },
            Operation{ "rerank", "llama-cpp", llm::CreateLlamaCppRerank },
            Operation{ "pooling", "vllm", llm::CreateVllmPooling },
            Operation{ "classify", "vllm", llm::CreateVllmClassify },
            Operation{ "score", "vllm", llm::CreateVllmScore },
            Operation{ "generative-score", "vllm", llm::CreateVllmGenerativeScore },
            Operation{ "batch-chat", "vllm", llm::CreateVllmBatchChat },
            Operation{ "render", "vllm", llm::CreateVllmRender },
            Operation{ "derender", "vllm", llm::CreateVllmDerender },
            Operation{ "cohere-embed", "vllm", llm::CreateVllmCohereEmbed },
            Operation{ "moderations", "text-generation-webui", llm::CreateTgModerations },
            Operation{ "tg-image", "text-generation-webui", llm::CreateTgImageGeneration },
            Operation{ "chat-prompt", "text-generation-webui", llm::CreateTgChatPrompt },
            Operation{ "decision", "vllm", llm::CreateVllmDecision },
            Operation{ "decision", "lm-studio", llm::CreateLmstudioDecision },
            Operation{ "systemone", "vllm", llm::CreateVllmSystemOne },
            Operation{ "systemone", "lm-studio", llm::CreateLmstudioSystemOne },
            Operation{ "systemone", "ollama", llm::CreateOllamaSystemOne },
            Operation{ "count-response-tokens", "llama-cpp", llm::CountOpenAiResponseInputTokens },
            Operation{ "count-chat-tokens", "llama-cpp", llm::CountOpenAiChatCompletionInputTokens },
            Operation{ "health", "vllm", llm::CheckVllmHealth },
            Operation{ "health", "llama-cpp", llm::CheckLlamaCppHealth },
            Operation{ "health", "ollama", llm::CheckOllamaHealth },
            Operation{ "health", "koboldcpp", llm::CheckKcHealth },
            Operation{ "health", "text-generation-webui", llm::CheckTgHealth },
            Operation{ "metrics", "llama-cpp", llm::GetLlamaCppMetrics },
            Operation{ "properties", "llama-cpp", llm::GetLlamaCppProperties },
            Operation{ "properties", "koboldcpp", llm::GetKcProperties },
            Operation{ "version", "ollama", llm::GetOllamaVersion },
            Operation{ "version", "koboldcpp", llm::GetOllamaVersion },
            Operation{ "running-models", "ollama", llm::ListRunningModels },
            Operation{ "running-models", "koboldcpp", llm::ListRunningModels },
            Operation{ "usage", "ollama", llm::GetOllamaUsage },
            Operation{ "balance", "ollama", llm::GetOllamaBalance },
            Operation{ "cloud-status", "ollama", llm::GetOllamaCloudStatus },
            Operation{ "account", "ollama", llm::GetOllamaAccount },
            Operation{ "signout", "ollama", llm::SignoutOllamaAccount },
            Operation{ "disconnect", "ollama", llm::DisconnectOllamaAccount },
            Operation{ "show-model", "ollama", llm::ShowModel },
            Operation{ "show-model", "koboldcpp", llm::ShowModel },
            Operation{ "show-model", "lm-studio", llm::ShowModel },
            Operation{ "blob-check", "ollama", llm::CheckOllamaBlob },
            Operation{ "recommendations", "ollama", llm::ListOllamaModelRecommendations },
            Operation{ "web-search", "ollama", llm::SearchOllamaWeb },
            Operation{ "web-search", "koboldcpp", llm::SearchKcWeb },
            Operation{ "web-fetch", "ollama", llm::FetchOllamaWeb },
            Operation{ "loras", "vllm", llm::ListVllmLoras },
            Operation{ "loras", "llama-cpp", llm::ListLlamaCppLoras },
            Operation{ "loras", "text-generation-webui", llm::ListTgLoras },
            Operation{ "loras", "koboldcpp", llm::ListKcImageLoras },
            Operation{ "lora", "vllm", llm::ManageVllmLora },
            Operation{ "lora", "text-generation-webui", llm::ManageTgLoras },
            Operation{ "apply-template", "llama-cpp", llm::CreateLlamaCppApplyTemplate },
            Operation{ "vertex-predict", "llama-cpp", +[](const Config& cfg, Executor executor)
                { return llm::PredictLlamaCppVertexAi(cfg, executor, {}, {}); } },
            Operation{ "compact", "ollama", llm::CompactOllamaResponse },
            Operation{ "response-get", "vllm", llm::GetVllmResponse },
            Operation{ "response-cancel", "vllm", llm::CancelVllmResponse },
            Operation{ "voices", "koboldcpp", llm::ListKcSpeakers },
            Operation{ "voices", "vllm", llm::ListVllmOmniVoices },
            Operation{ "voice-delete", "vllm", llm::DeleteVllmOmniVoice },
            Operation{ "music-prepare", "koboldcpp", llm::PrepareKcMusic },
            Operation{ "video-list", "vllm", llm::ListVllmOmniVideos },
            Operation{ "video-get", "vllm", llm::GetVllmOmniVideo },
            Operation{ "video-delete", "vllm", llm::DeleteVllmOmniVideo },
            Operation{ "image-progress", "koboldcpp", llm::GetKcImageProgress },
            Operation{ "image-result", "koboldcpp", llm::GetKcImageResult },
            Operation{ "image-options", "koboldcpp", llm::GetKcImageOptions },
            Operation{ "image-models", "koboldcpp", llm::ListKcImageModels },
            Operation{ "image-loras", "koboldcpp", llm::ListKcImageLoras },
            Operation{ "image-samplers", "koboldcpp", llm::ListKcImageSamplers },
            Operation{ "image-schedulers", "koboldcpp", llm::ListKcImageSchedulers },
            Operation{ "image-upscalers", "koboldcpp", llm::ListKcImageUpscalers },
            Operation{ "image-latent-upscale-modes", "koboldcpp", llm::ListKcImageLatentUpscaleModes },
            Operation{ "json-to-grammar", "koboldcpp", llm::ConvertKcJsonToGrammar }
        };
    }

    std::optional<std::string> ExecuteTextOperation(std::string_view operation, const Config& cfg,
        const public_api::HttpExecutor& executor, const public_api::HttpStreamExecutor& stream,
        const public_api::HttpStreamHandler& handler)
    {
        const auto& backend{ cfg.llm.backend_name };
        for (const auto& entry : operations)
            if (entry.name == operation && entry.backend == backend) return entry.execute(cfg, executor);
        if (operation == "messages" && (backend == "text-generation-webui" || backend == "koboldcpp"
            || backend == "lm-studio" || backend == "vllm" || backend == "llama-cpp" || backend == "ollama"))
            return llm::CreateAnthropicMessages(cfg, executor, stream, handler);
        if (operation == "count-message-tokens" && (backend == "vllm" || backend == "llama-cpp"))
            return llm::CountAnthropicMessageTokens(cfg, executor);
        if (operation == "lora" && backend == "llama-cpp" && cfg.llm.model_action == "set")
            return llm::SetLlamaCppLoras(cfg, executor);
        if (operation == "get-model" && (backend == "text-generation-webui" || backend == "ollama"))
            return llm::GetOpenaiModel(cfg, executor);
        if (operation == "model-info" && backend == "text-generation-webui") return llm::GetTgModelInfo(cfg, executor);
        if (operation == "billing" && backend == "text-generation-webui") return llm::GetTgBillingUsage(cfg, executor);
        if (operation == "logits" && backend == "text-generation-webui") return llm::GetTgLogits(cfg, executor);
        if (operation == "info" && backend == "koboldcpp") return llm::GetKcInfo(cfg, executor);
        if (operation == "admin-options" && backend == "koboldcpp") return llm::ListKcAdminOptions(cfg, executor);
        if (operation == "reload-config" && backend == "koboldcpp") return llm::ReloadKcConfig(cfg, executor);
        if (operation == "admin-state" && backend == "koboldcpp") return llm::ManageKcAdminState(cfg, executor);
        if (operation == "server-feature" && backend == "koboldcpp") return llm::ManageKcServerFeature(cfg, executor);
        if (operation == "kc-generation" && backend == "koboldcpp") return llm::ManageKcGeneration(cfg, executor);
        if (operation == "kc-generation-stream" && backend == "koboldcpp")
        {
            if (!handler) throw std::invalid_argument{ "stream handler" };
            llm::StreamKcGeneration(cfg, stream, handler);
            return std::string{};
        }
        if (operation == "chat" && backend == "lm-studio") return llm::CreateLmstudioChat(cfg, executor, stream, handler);
        if (operation == "completion" && backend == "llama-cpp") return llm::CreateLlamaCppCompletion(cfg, executor, stream, handler);
        if (operation == "infill" && backend == "llama-cpp") return llm::CreateLlamaCppInfill(cfg, executor, stream, handler);
        if (operation == "token-generation" && backend == "vllm") return llm::CreateVllmTokenGeneration(cfg, executor, stream, handler);
        if (operation == "cohere-chat" && backend == "vllm") return llm::CreateVllmCohereChat(cfg, executor);
        if (operation == "cohere-chat-stream" && backend == "vllm")
        {
            if (!handler) throw std::invalid_argument{ "stream handler" };
            return llm::StreamVllmCohereChat(cfg, stream, handler);
        }
        if (operation == "ollama-response" && backend == "ollama") return llm::CreateOllamaResponse(cfg, executor, stream, handler);
        if (backend == "llama-cpp")
        {
            if (operation == "storage-settings") return llm::LlamaCppStorageSettings(cfg, executor);
            if (operation == "tools-list") return llm::ListLlamaCppTools(cfg, executor);
            if (operation == "tools-call") return llm::CallLlamaCppTool(cfg, executor);
            if (operation == "task-output") return llm::GetLlamaCppTaskOutput(cfg, executor);
            if (operation == "task-stop") return llm::StopLlamaCppTask(cfg, executor);
            if (operation == "task-create") return llm::CreateLlamaCppTask(cfg, executor);
            if (operation == "task-events")
            {
                if (!handler) throw std::invalid_argument{ "stream handler" };
                llm::StreamLlamaCppTaskEvents(cfg, stream, handler);
                return std::string{};
            }
            if (operation == "slots") return llm::GetLlamaCppSlots(cfg, executor);
            if (operation == "slot") return llm::ManageLlamaCppSlot(cfg, executor);
            if (operation == "stream-control") return llm::ControlLlamaCppChatCompletion(cfg, executor);
            if (operation == "stream-lookup") return llm::LookupLlamaCppStreams(cfg, executor);
            if (operation == "stream-cancel") { llm::CancelLlamaCppStream(cfg, executor); return std::string{}; }
            if (operation == "stream-resume")
            {
                if (!handler) throw std::invalid_argument{ "stream handler" };
                llm::ResumeLlamaCppStream(cfg, stream, handler);
                return std::string{};
            }
        }
        if (operation == "server-action" && backend == "vllm") return llm::ExecuteVllmServerAction(cfg, executor);
        if (operation == "stop" && backend == "text-generation-webui") return llm::StopTgGeneration(cfg, executor);
        return std::nullopt;
    }

    std::optional<public_api::HttpResponseData> ExecuteMediaOperation(std::string_view operation,
        const Config& cfg, const public_api::HttpExecutor& executor,
        const public_api::HttpStreamExecutor& stream, const filesystem::FileReader& reader,
        const public_api::HttpStreamHandler& handler)
    {
        const auto& backend{ cfg.llm.backend_name };
        const auto json = [](std::string body)
        {
            return public_api::HttpResponseData{ 200, std::move(body), "application/json", false, {} };
        };
        const auto images = [](const std::vector<public_api::HttpResponseData>& responses)
        {
            nlohmann::json result = nlohmann::json::array();
            for (const auto& response : responses)
            {
                result.push_back({ { "content_type", response.content_type } });
                result.back()["data_base64"] = string_utils::Base64Encode(response.body);
            }
            return public_api::HttpResponseData{ 200, result.dump(), "application/json", false, {} };
        };
        if (backend == "vllm")
        {
            if (operation == "video") return json(llm::CreateVllmOmniVideo(cfg, executor, reader));
            if (operation == "video-sync") return llm::CreateSyncVllmOmniVideo(cfg, executor, reader);
            if (operation == "video-download") return llm::DownloadVllmOmniVideo(cfg, executor);
            if (operation == "video-segment") return json(llm::SegmentVllmOmniVideo(cfg, executor, reader));
            if (operation == "video-depth")
            {
                const auto result{ llm::EstimateVllmOmniVideoDepth(cfg, executor, reader) };
                nlohmann::json output = nlohmann::json::object();
                output["metadata"] = result.metadata;
                output["video_base64"] = string_utils::Base64Encode(result.video_data);
                output["depth_base64"] = string_utils::Base64Encode(result.depth_data);
                return json(output.dump());
            }
            if (operation == "video-bodies")
            {
                const auto result{ llm::EstimateVllmOmniVideoBodies(cfg, executor, reader) };
                nlohmann::json output = nlohmann::json::object();
                output["metadata"] = result.metadata;
                output["vertices_base64"] = string_utils::Base64Encode(result.vertices_data);
                return json(output.dump());
            }
            if (operation == "image-segment") return json(llm::SegmentVllmOmniImage(cfg, executor, reader));
            if (operation == "image-edit")
            {
                if (!stream) throw std::invalid_argument{ "stream executor" };
                return images(llm::EditVllmOmniImage(cfg, executor, stream, reader,
                    handler ? handler : public_api::HttpStreamHandler{}));
            }
            if (operation == "audio-generate") return llm::GenerateVllmOmniAudio(cfg, executor);
            if (operation == "speech-batch") return json(llm::CreateVllmOmniSpeechBatch(cfg, executor));
            if (operation == "voice-upload") return json(llm::UploadVllmOmniVoice(cfg, executor, reader));
        }
        if (backend == "koboldcpp")
        {
            if (operation == "image-edit") return llm::EditKcImage(cfg, executor, reader);
            if (operation == "image-interrogate") return json(llm::InterrogateKcImage(cfg, executor, reader));
            if (operation == "image-upscale") return llm::UpscaleKcImage(cfg, executor, reader);
            if (operation == "image-upscale-batch") return images(llm::UpscaleKcImagesBatch(cfg, executor, reader));
            if (operation == "music") return llm::GenerateKcMusic(cfg, executor, reader);
            if (operation == "music-transcribe") return json(llm::TranscribeKcMusic(cfg, executor, reader));
            if (operation == "tts") return llm::CreateKcTts(cfg, executor);
        }
        if (backend == "llama-cpp")
        {
            if (operation == "tts") return llm::CreateLlamaCppTts(cfg, executor, stream, reader, handler);
            if (operation == "transcribe") return json(llm::CreateLlamaCppTranscription(cfg, executor, reader));
        }
        return std::nullopt;
    }
}
