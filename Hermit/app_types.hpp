#ifndef HERMIT_APP_TYPES_HPP
#define HERMIT_APP_TYPES_HPP

#include <string>
#include <string_view>
#include <vector>

namespace hermit
{
    struct Item
    {
        std::string head;
        std::vector<std::string> descriptions;
    };

    enum class CommandMode
    {
        kTg, kKc, kLmStudio, kLlamaCpp, kVllm, kOllama, kSd, kSb, kCu, kListModels, kListRunningModels, kShowModel, kGetOllamaVersion,
        kGetOllamaUsage, kGetOllamaBalance, kGetOllamaCloudStatus, kGetOllamaAccount, kSignoutOllamaAccount,
        kDisconnectOllamaAccount,
        kCheckOllamaBlob, kCreateOllamaBlob,
        kListOllamaModelRecommendations, kSearchOllamaWeb, kSearchKcWeb, kFetchOllamaWeb,
        kManageOllamaModel, kManageLmStudioModel, kManageLlamaCppModel, kDownloadLlamaCppModel, kDeleteLlamaCppModel,
        kListOpenAiModels, kGetOpenAiModel, kCreateLmStudioChat, kCreateOpenAiResponse, kCreateLmStudioDecision,
        kCountOpenAiResponseInputTokens, kCountOpenAiChatCompletionInputTokens,
        kCreateVllmDecision, kCreateVllmSystemOne,
        kCreateAnthropicMessages, kCountAnthropicMessageTokens, kCreateLmStudioSystemone, kCreateOllamaSystemOne, kCreateVllmBatchChat, kCreateVllmRerank, kCreateLlamaCppRerank, kCreateVllmPooling,
        kCreateVllmClassify, kCreateVllmScore, kCreateVllmGenerativeScore, kCreateVllmRender, kCreateVllmDerender, kCreateVllmTokenGeneration,
        kCreateVllmCohereChat, kStreamVllmCohereChat, kCreateVllmCohereEmbed,
        kCreateOllamaChat, kCreateOllamaGenerate, kCreateOllamaResponse, kCompactOllamaResponse, kCreateOllamaSpeech, kCreateKcTts, kCreateVllmOmniSpeech, kGenerateVllmOmniAudio, kPrepareKcMusic, kGenerateKcMusic, kTranscribeKcMusic, kCreateLlamaCppCompletion, kCreateLlamaCppInfill, kCreateLlamaCppSpeech, kCreateLlamaCppTranscription,
        kPredictLlamaCppVertexAi,
        kListKcSpeakers, kListVllmOmniVoices, kUploadVllmOmniVoice, kDeleteVllmOmniVoice,
        kTranscribeTgAudio, kTranscribeKcAudio, kTranscribeVllmAudio, kTranslateVllmAudio, kTranscribeOllamaAudio, kTranslateOllamaAudio,
        kTranscribeLlamaCppRealtime, kTranscribeVllmRealtime, kCreateVllmOmniSpeechStream, kCreateVllmOmniSpeechBatch,
        kCreateLlamaCppChatControl, kResumeLlamaCppStream, kLookupLlamaCppStreams, kCancelLlamaCppStream,
        kCreateTgModerations, kCreateTgImageGeneration, kCreateKcImageGeneration, kCreateVllmOmniImageGeneration, kSegmentVllmOmniImage, kEditVllmOmniImage, kCreateVllmOmniVideo, kCreateSyncVllmOmniVideo, kListVllmOmniVideos, kGetVllmOmniVideo, kDownloadVllmOmniVideo, kDeleteVllmOmniVideo, kEditKcImage, kInterrogateKcImage, kGetKcImageProgress, kGetKcImageResult, kListKcImageModels, kListKcImageSamplers, kListKcImageSchedulers, kListKcImageUpscalers, kUpscaleKcImage, kUpscaleKcImagesBatch, kCheckTgHealth,
        kGetTgModelInfo, kManageTgModel, kStopTgGeneration, kGetTgLogits, kCreateTgChatPrompt, kGetKcInfo,
        kListKcAdminOptions, kReloadKcConfig, kManageKcAdminState, kManageKcServerFeature,
        kListTgLoras, kManageTgLoras, kListVllmLoras, kManageVllmLora, kListLlamaCppLoras, kSetLlamaCppLoras, kListKcImageLoras,
        kCheckVllmHealth, kCheckLlamaCppHealth, kCheckOllamaHealth, kGetLlamaCppSlots,
        kGetLlamaCppMetrics, kGetLlamaCppProperties, kManageLlamaCppSlot, kCreateLlamaCppApplyTemplate, kExecuteVllmServerAction,
        kManageComfyuiApi, kManageSdApi, kRequestSdApi, kStreamSdApi, kWebsocketSdApi, kGradioSdApi, kRequestLlmApi, kCallKcMcp, kStreamLlmApi, kLlmApiWebSocketHandshake,
        kLlmApiWebSocket,
        kCreateSbEditorSynthesis,
        kCreateEmbeddings, kTokenize, kDetokenize, kConvertKcJsonToGrammar,
        kStreamKcGeneration, kCheckKcGeneration, kAbortKcGeneration, kGetKcLogprobs,
        kExtractPngParameters, kCreateProcess, kTerminateProcess
    };

    CommandMode StringToCommandMode(std::string_view name);
}

#endif
