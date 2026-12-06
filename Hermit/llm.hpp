#ifndef HERMIT_LLM_HPP
#define HERMIT_LLM_HPP

#include <string>
#include <string_view>
#include <vector>

#include "nlohmann/json.hpp"
#include "config.hpp"
#include "tcp.hpp"
#include "public_types.hpp"
#include "filesystem.hpp"

namespace hermit
{
    namespace llm
    {
        struct VllmOmniVideoDepthResult
        {
            std::string video_data;
            std::string depth_data;
            nlohmann::json metadata;
        };

        struct VllmOmniVideoBodiesResult
        {
            std::string vertices_data;
            nlohmann::json metadata;
        };

        void ReadParagraphsFile(Config& cfg);
        std::string ListModels(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string ListVllmLoras(const Config&, const public_api::HttpExecutor&);
        std::string ManageVllmLora(const Config&, const public_api::HttpExecutor&);
        std::string ListLlamaCppLoras(const Config&, const public_api::HttpExecutor&);
        std::string SetLlamaCppLoras(const Config&, const public_api::HttpExecutor&);
        std::string CheckVllmHealth(const Config&, const public_api::HttpExecutor&);
        std::string CheckLlamaCppHealth(const Config&, const public_api::HttpExecutor&);
        std::string CheckOllamaHealth(const Config&, const public_api::HttpExecutor&);
        std::string ExecuteVllmServerAction(const Config&, const public_api::HttpExecutor&);
        std::string ListOpenaiModels(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string GetOpenaiModel(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string GetKcInfo(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string GetKcProperties(const Config&, const public_api::HttpExecutor&);
        std::string ListKcAdminOptions(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string ReloadKcConfig(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string ManageKcAdminState(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string ListRunningModels(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string GetOllamaVersion(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string GetOllamaUsage(const Config&, const public_api::HttpExecutor&);
        std::string GetOllamaBalance(const Config&, const public_api::HttpExecutor&);
        std::string GetOllamaCloudStatus(const Config&, const public_api::HttpExecutor&);
        std::string GetOllamaAccount(const Config&, const public_api::HttpExecutor&);
        std::string SignoutOllamaAccount(const Config&, const public_api::HttpExecutor&);
        std::string DisconnectOllamaAccount(const Config&, const public_api::HttpExecutor&);
        std::string CheckOllamaBlob(const Config&, const public_api::HttpExecutor&);
        std::string CreateOllamaBlob(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        std::string ListOllamaModelRecommendations(const Config&, const public_api::HttpExecutor&);
        std::string SearchOllamaWeb(const Config&, const public_api::HttpExecutor&);
        std::string SearchKcWeb(const Config&, const public_api::HttpExecutor&);
        std::string ManageKcServerFeature(const Config&, const public_api::HttpExecutor&);
        std::string FetchOllamaWeb(const Config&, const public_api::HttpExecutor&);
        std::string ShowModel(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string ManageOllamaModel(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string ManageLmstudioModel(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string ManageLlamaCppModel(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string DownloadLlamaCppModel(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string DeleteLlamaCppModel(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string GetLlamaCppSlots(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string GetLlamaCppMetrics(const Config&, const public_api::HttpExecutor&);
        std::string GetLlamaCppProperties(const Config&, const public_api::HttpExecutor&);
        std::string ManageLlamaCppSlot(const Config&, const public_api::HttpExecutor&);
        std::string CreateLlamaCppApplyTemplate(const Config&, const public_api::HttpExecutor&);
        std::string CreateLmstudioChat(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string CreateOllamaChat(const Config&, const public_api::HttpExecutor&);
        std::string CreateOllamaChat(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&);
        std::string CreateOllamaGenerate(const Config&, const public_api::HttpExecutor&);
        std::string CreateOllamaGenerate(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&);
        std::string CreateLmstudioChat(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler);
        std::string CreateOpenAiResponse(const Config&, const public_api::HttpExecutor&);
        std::string CountOpenAiResponseInputTokens(const Config&, const public_api::HttpExecutor&);
        std::string CountOpenAiChatCompletionInputTokens(const Config&, const public_api::HttpExecutor&);
        std::string CreateOllamaResponse(const Config&, const public_api::HttpExecutor&);
        std::string CompactOllamaResponse(const Config&, const public_api::HttpExecutor&);
        std::string CreateOpenAiResponse(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&);
        std::string CreateOllamaResponse(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&);
        public_api::HttpStreamResponseData CreateOpenAiResponseStream(const Config&,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&);
        std::string CreateLmstudioDecision(const Config&, const public_api::HttpExecutor&);
        std::string CreateVllmDecision(const Config&, const public_api::HttpExecutor&);
        std::string CreateVllmSystemOne(const Config&, const public_api::HttpExecutor&);
        std::string CreateAnthropicMessages(const Config&, const public_api::HttpExecutor&);
        std::string CreateAnthropicMessages(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&);
        std::string CountAnthropicMessageTokens(const Config&, const public_api::HttpExecutor&);
        std::string CreateLmstudioSystemOne(const Config&, const public_api::HttpExecutor&);
        std::string CreateOllamaSystemOne(const Config&, const public_api::HttpExecutor&);
        std::string CreateVllmBatchChat(const Config&, const public_api::HttpExecutor&);
        std::string CreateVllmRerank(const Config&, const public_api::HttpExecutor&);
        std::string CreateLlamaCppRerank(const Config&, const public_api::HttpExecutor&);
        std::string CreateVllmPooling(const Config&, const public_api::HttpExecutor&);
        std::string CreateVllmClassify(const Config&, const public_api::HttpExecutor&);
        std::string CreateVllmScore(const Config&, const public_api::HttpExecutor&);
        std::string CreateVllmGenerativeScore(const Config&, const public_api::HttpExecutor&);
        std::string CreateVllmRender(const Config&, const public_api::HttpExecutor&);
        std::string CreateVllmDerender(const Config&, const public_api::HttpExecutor&);
        std::string CreateVllmTokenGeneration(const Config&, const public_api::HttpExecutor&);
        std::string CreateVllmTokenGeneration(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&);
        std::string CreateVllmCohereChat(const Config&, const public_api::HttpExecutor&);
        std::string StreamVllmCohereChat(const Config&, const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&);
        std::string CreateVllmCohereEmbed(const Config&, const public_api::HttpExecutor&);
        std::string CreateTgModerations(const Config&, const public_api::HttpExecutor&);
        std::string CreateTgImageGeneration(const Config&, const public_api::HttpExecutor&);
        public_api::HttpResponseData CreateKcImageGeneration(const Config&, const public_api::HttpExecutor&);
        std::vector<public_api::HttpResponseData> CreateVllmOmniImageGeneration(const Config&, const public_api::HttpExecutor&);
        std::string SegmentVllmOmniImage(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        std::vector<public_api::HttpResponseData> EditVllmOmniImage(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&, const filesystem::FileReader&, const public_api::HttpStreamHandler&);
        std::string CreateVllmOmniVideo(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        public_api::HttpResponseData CreateSyncVllmOmniVideo(const Config&, const public_api::HttpExecutor&,
            const filesystem::FileReader&);
        std::string ListVllmOmniVideos(const Config&, const public_api::HttpExecutor&);
        std::string GetVllmOmniVideo(const Config&, const public_api::HttpExecutor&);
        public_api::HttpResponseData DownloadVllmOmniVideo(const Config&, const public_api::HttpExecutor&);
        std::string DeleteVllmOmniVideo(const Config&, const public_api::HttpExecutor&);
        std::string SegmentVllmOmniVideo(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        VllmOmniVideoDepthResult EstimateVllmOmniVideoDepth(const Config&, const public_api::HttpExecutor&,
            const filesystem::FileReader&);
        VllmOmniVideoBodiesResult EstimateVllmOmniVideoBodies(const Config&, const public_api::HttpExecutor&,
            const filesystem::FileReader&);
        public_api::HttpResponseData EditKcImage(const Config&, const public_api::HttpExecutor&,
            const filesystem::FileReader&);
        std::string InterrogateKcImage(const Config&, const public_api::HttpExecutor&,
            const filesystem::FileReader&);
        std::string GetKcImageProgress(const Config&, const public_api::HttpExecutor&);
        std::string GetKcImageResult(const Config&, const public_api::HttpExecutor&);
        std::string GetKcImageOptions(const Config&, const public_api::HttpExecutor&);
        std::string ListKcImageModels(const Config&, const public_api::HttpExecutor&);
        std::string ListKcImageLoras(const Config&, const public_api::HttpExecutor&);
        std::string ListKcImageUpscalers(const Config&, const public_api::HttpExecutor&);
        std::string ListKcImageLatentUpscaleModes(const Config&, const public_api::HttpExecutor&);
        std::string ListKcImageSamplers(const Config&, const public_api::HttpExecutor&);
        std::string ListKcImageSchedulers(const Config&, const public_api::HttpExecutor&);
        std::vector<public_api::HttpResponseData> UpscaleKcImagesBatch(const Config&, const public_api::HttpExecutor&,
            const filesystem::FileReader&);
        public_api::HttpResponseData UpscaleKcImage(const Config&, const public_api::HttpExecutor&,
            const filesystem::FileReader&);
        std::string CheckTgHealth(const Config&, const public_api::HttpExecutor&);
        std::string GetTgModelInfo(const Config&, const public_api::HttpExecutor&);
        std::string GetTgBillingUsage(const Config&, const public_api::HttpExecutor&);
        std::string ManageTgModel(const Config&, const public_api::HttpExecutor&);
        std::string StopTgGeneration(const Config&, const public_api::HttpExecutor&);
        std::string GetTgLogits(const Config&, const public_api::HttpExecutor&);
        std::string CreateTgChatPrompt(const Config&, const public_api::HttpExecutor&);
        std::string ListTgLoras(const Config&, const public_api::HttpExecutor&);
        std::string ManageTgLoras(const Config&, const public_api::HttpExecutor&);
        std::string EncodeTgTokens(const Config&, const public_api::HttpExecutor&);
        std::string DecodeTgTokens(const Config&, const public_api::HttpExecutor&);
        public_api::HttpResponseData MakeApiRequest(const Config&, const public_api::HttpExecutor&);
        public_api::HttpResponseData CallKcMcp(const Config&, const public_api::HttpExecutor&);
        std::string CreateLlamaCppCompletion(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&);
        std::string CreateLlamaCppInfill(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&);
        public_api::HttpResponseData CreateLlamaCppSpeech(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&);
        public_api::HttpResponseData CreateOllamaSpeech(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&);
        public_api::HttpResponseData CreateVllmOmniSpeech(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&);
        public_api::HttpResponseData GenerateVllmOmniAudio(const Config&, const public_api::HttpExecutor&);
        std::string CreateVllmOmniSpeechBatch(const Config&, const public_api::HttpExecutor&);
        std::vector<std::string> CreateVllmOmniSpeechStream(const Config&, const public_api::WebsocketSessionExecutor&,
            const filesystem::FileReader&);
        void StreamVllmOmniVideo(const Config&, const public_api::WebsocketSessionExecutor&,
            const filesystem::FileReader&, const public_api::HttpStreamHandler&);
        void StreamVllmOmniVideoOutput(const Config&, const public_api::WebsocketSessionExecutor&,
            const filesystem::FileReader&, const filesystem::FileWriter&, const public_api::HttpStreamHandler&);
        public_api::HttpResponseData CreateKcTts(const Config&, const public_api::HttpExecutor&);
        std::string ListKcSpeakers(const Config&, const public_api::HttpExecutor&);
        std::string ListVllmOmniVoices(const Config&, const public_api::HttpExecutor&);
        std::string UploadVllmOmniVoice(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        std::string DeleteVllmOmniVoice(const Config&, const public_api::HttpExecutor&);
        std::string PrepareKcMusic(const Config&, const public_api::HttpExecutor&);
        public_api::HttpResponseData GenerateKcMusic(const Config&, const public_api::HttpExecutor&,
            const filesystem::FileReader&);
        public_api::HttpResponseData CreateLlamaCppTts(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&, const filesystem::FileReader&);
        std::string CreateLlamaCppTranscription(const Config&, const public_api::HttpExecutor&,
            const filesystem::FileReader&);
        std::string PredictLlamaCppVertexAi(const Config&, const public_api::HttpExecutor&,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&);
        std::string TranscribeVllmAudio(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        std::string TranscribeTgAudio(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        std::string TranscribeKcAudio(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        std::string TranscribeKcMusic(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        bool TranscribeVllmAudio(const Config&, const public_api::HttpExecutor&, const public_api::HttpStreamExecutor&,
            const filesystem::FileReader&, const public_api::HttpStreamHandler&);
        std::string TranslateVllmAudio(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        bool TranslateVllmAudio(const Config&, const public_api::HttpExecutor&, const public_api::HttpStreamExecutor&,
            const filesystem::FileReader&, const public_api::HttpStreamHandler&);
        std::string TranscribeOllamaAudio(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        bool TranscribeOllamaAudio(const Config&, const public_api::HttpExecutor&, const public_api::HttpStreamExecutor&,
            const filesystem::FileReader&, const public_api::HttpStreamHandler&);
        std::string TranslateOllamaAudio(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        bool TranslateOllamaAudio(const Config&, const public_api::HttpExecutor&, const public_api::HttpStreamExecutor&,
            const filesystem::FileReader&, const public_api::HttpStreamHandler&);
        void TranscribeLlamaCppRealtime(const Config&, const public_api::WebsocketSessionExecutor&,
            const filesystem::FileReader&, const public_api::HttpStreamHandler&);
        void TranscribeVllmRealtime(const Config&, const public_api::WebsocketSessionExecutor&,
            const filesystem::FileReader&, const public_api::HttpStreamHandler&);
        void RunVllmOmniDuplexSession(const Config&, const public_api::WebsocketSessionExecutor&,
            const filesystem::FileReader&, const public_api::HttpStreamHandler&);
        void RunVllmOmniOpenPiSession(const Config&, const public_api::WebsocketFrameSessionExecutor&,
            const filesystem::FileReader&, const public_api::HttpStreamHandler&);
        std::string ControlLlamaCppChatCompletion(const Config&, const public_api::HttpExecutor&);
        public_api::HttpStreamResponseData ResumeLlamaCppStream(const Config&, const public_api::HttpStreamExecutor&,
            const public_api::HttpStreamHandler&);
        std::string LookupLlamaCppStreams(const Config&, const public_api::HttpExecutor&);
        void CancelLlamaCppStream(const Config&, const public_api::HttpExecutor&);
        public_api::HttpResponseData MakeApiRequest(const Config&, const public_api::HttpExecutor&, const filesystem::FileReader&);
        void PerformApiWebsocketHandshake(const Config&, const public_api::WebsocketHandshakeExecutor&);
        void PerformApiWebsocket(const Config&, const public_api::WebsocketExecutor&, const filesystem::FileReader&,
            const public_api::WebsocketMessageHandler&);
        public_api::HttpStreamResponseData StreamApiRequest(const Config&, const public_api::HttpStreamExecutor&,
            const public_api::HttpStreamHandler&);
        public_api::HttpStreamResponseData StreamApiRequest(const Config&, const public_api::HttpStreamExecutor&,
            const public_api::HttpStreamHandler&, const filesystem::FileReader&);
        std::string CreateEmbeddings(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string Tokenize(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string Detokenize(const Config& cfg, const public_api::HttpExecutor& executor);
        std::string ConvertKcJsonToGrammar(const Config& cfg, const public_api::HttpExecutor& executor);
        public_api::HttpStreamResponseData StreamKcGeneration(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler);
        std::string ManageKcGeneration(const Config& cfg, const public_api::HttpExecutor& executor);
        void InitChatMode(Config& cfg);
        std::vector<Item> ParseItemList(std::string_view str);
        void WriteItemList(const Config& cfg, std::string_view task);
        std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params, int max_tokens);
        std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params, int max_tokens, const Tcp::RequestExecutor& executor);
        std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params, int max_tokens, const public_api::HttpExecutor& executor);
        std::string SendCompletionsRequest(const Config& cfg, std::string_view prompt, const LlmBackendParameters& params, int max_tokens, const public_api::HttpStreamExecutor& executor);
        std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params, const nlohmann::json& messages);
        std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params, const nlohmann::json& messages, const Tcp::RequestExecutor& executor);
        std::string SendChatCompletionsRequest(const Config& cfg, const LlmBackendParameters& params, const nlohmann::json& messages, const public_api::HttpExecutor& executor);
        int SendTokenCountRequest(const Config& cfg, std::string_view prompt, const Tcp::RequestExecutor& executor);
        int SendTokenCountRequest(const Config& cfg, std::string_view prompt, const public_api::HttpExecutor& executor);
        std::string Completions(const Config& cfg, std::string_view prompt, const Context& ctx);
        std::string Completions(const Config& cfg, std::string_view prompt, const Context& ctx, const Tcp::RequestExecutor& executor);
        std::string Completions(const Config& cfg, std::string_view prompt, const Context& ctx, const public_api::HttpExecutor& executor);
        std::string ChatCompletions(const Config& cfg, const Context& ctx, const nlohmann::json& messages);
        void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx);
        void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx, const filesystem::FileWriter& writer);
        void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const Tcp::RequestExecutor& executor);
        void CompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const public_api::HttpExecutor& executor);
        std::string GenerateUuidV4();
        std::string GenerateChatFilename();
        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx);
        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx, const filesystem::FileWriter& writer);
        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const public_api::HttpExecutor& executor, const filesystem::FileReader& reader);
        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const Tcp::RequestExecutor& executor, const filesystem::FileReader& reader);
        void WriteCodeBlock(const Config& cfg, std::string_view markdown);
        void WriteCodeBlock(const Config& cfg, std::string_view markdown, const filesystem::FileWriter& writer);
        using CodeBlocks = StringUnorderedMap<std::string>;
        CodeBlocks ExtractCodeBlockFromMarkdown(std::string_view markdown_content);
        std::string RemoveReasoning(std::string_view response, std::string_view prefix, std::string_view suffix);
    } // namespace llm

}

#endif
