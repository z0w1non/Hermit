#ifndef HERMIT_APP_TYPES_HPP
#define HERMIT_APP_TYPES_HPP

#include <string_view>

namespace hermit
{
    enum class CommandMode
    {
        kTg, kKc, kLmStudio, kLlamaCpp, kVllm, kOllama, kSd, kSb, kCu, kListModels, kListRunningModels, kShowModel, kGetOllamaVersion,
        kGetOllamaUsage, kGetOllamaBalance, kGetOllamaCloudStatus, kGetOllamaAccount, kSignoutOllamaAccount,
        kDisconnectOllamaAccount,
        kCheckOllamaBlob, kCreateOllamaBlob,
        kListOllamaModelRecommendations, kSearchOllamaWeb, kSearchKcWeb, kFetchOllamaWeb,
        kManageOllamaModel, kManageLmStudioModel, kManageLlamaCppModel, kDownloadLlamaCppModel, kDeleteLlamaCppModel,
        kListOpenAiModels, kGetOpenAiModel, kCreateLmStudioChat, kCreateOpenAiResponse, kCreateLmStudioDecision,
        kCountOpenAiResponseInputTokens, kCountOpenAiChatCompletionInputTokens, kGetVllmResponse, kCancelVllmResponse,
        kCreateVllmDecision, kCreateVllmSystemOne,
        kCreateAnthropicMessages, kCountAnthropicMessageTokens, kCreateLmStudioSystemone, kCreateOllamaSystemOne, kCreateVllmBatchChat, kCreateVllmRerank, kCreateLlamaCppRerank, kCreateVllmPooling,
        kCreateVllmClassify, kCreateVllmScore, kCreateVllmGenerativeScore, kCreateVllmRender, kCreateVllmDerender, kCreateVllmTokenGeneration,
        kCreateVllmCohereChat, kStreamVllmCohereChat, kCreateVllmCohereEmbed,
        kCreateOllamaChat, kCreateOllamaGenerate, kCreateOllamaResponse, kCompactOllamaResponse, kCreateOllamaSpeech, kCreateKcTts, kCreateVllmOmniSpeech, kGenerateVllmOmniAudio, kPrepareKcMusic, kGenerateKcMusic, kTranscribeKcMusic, kCreateLlamaCppCompletion, kCreateLlamaCppInfill, kCreateLlamaCppSpeech, kCreateLlamaCppTranscription,
        kPredictLlamaCppVertexAi,
        kListKcSpeakers, kListVllmOmniVoices, kUploadVllmOmniVoice, kDeleteVllmOmniVoice,
        kTranscribeTgAudio, kTranscribeKcAudio, kTranscribeVllmAudio, kTranslateVllmAudio, kTranscribeOllamaAudio, kTranslateOllamaAudio,
        kTranscribeLlamaCppRealtime, kTranscribeVllmRealtime, kCreateVllmOmniDuplexSession, kRunVllmOmniOpenPiSession,
        kCreateVllmOmniSpeechStream, kCreateVllmOmniSpeechBatch,
        kCreateLlamaCppChatControl, kResumeLlamaCppStream, kLookupLlamaCppStreams, kCancelLlamaCppStream,
        kCreateTgModerations, kCreateTgImageGeneration, kCreateKcImageGeneration, kCreateVllmOmniImageGeneration, kSegmentVllmOmniImage, kEditVllmOmniImage, kCreateVllmOmniVideo, kCreateSyncVllmOmniVideo, kStreamVllmOmniVideo, kStreamVllmOmniVideoOutput, kSegmentVllmOmniVideo, kEstimateVllmOmniVideoDepth, kEstimateVllmOmniVideoBodies, kListVllmOmniVideos, kGetVllmOmniVideo, kDownloadVllmOmniVideo, kDeleteVllmOmniVideo, kEditKcImage, kInterrogateKcImage, kGetKcImageProgress, kGetKcImageResult, kGetKcImageOptions, kListKcImageModels, kListKcImageSamplers, kListKcImageSchedulers, kListKcImageUpscalers, kListKcImageLatentUpscaleModes, kUpscaleKcImage, kUpscaleKcImagesBatch, kCheckTgHealth,
        kGetTgModelInfo, kManageTgModel, kStopTgGeneration, kGetTgLogits, kCreateTgChatPrompt, kGetTgBillingUsage, kGetKcInfo,
        kListKcAdminOptions, kReloadKcConfig, kManageKcAdminState, kManageKcServerFeature,
        kListTgLoras, kManageTgLoras, kListVllmLoras, kManageVllmLora, kListLlamaCppLoras, kSetLlamaCppLoras, kListKcImageLoras,
        kCheckVllmHealth, kCheckLlamaCppHealth, kCheckOllamaHealth, kCheckKcHealth, kCallLlamaCppTool, kListLlamaCppTools, kGetLlamaCppSlots, kLlamaCppStorageSettings, kGetLlamaCppTaskOutput, kStopLlamaCppTask, kCreateLlamaCppTask, kStreamLlamaCppTaskEvents,
        kGetLlamaCppMetrics, kGetLlamaCppProperties, kGetKcProperties, kManageLlamaCppSlot, kCreateLlamaCppApplyTemplate, kExecuteVllmServerAction,
        kManageComfyuiApi, kManageSdApi, kRequestSdApi, kStreamSdApi, kWebsocketSdApi, kGradioSdApi, kRequestLlmApi, kCallKcMcp, kStreamLlmApi, kLlmApiWebSocketHandshake,
        kLlmApiWebSocket,
        kCreateSbEditorSynthesis,
        kCreateEmbeddings, kTokenize, kDetokenize, kConvertKcJsonToGrammar,
        kStreamKcGeneration, kCheckKcGeneration, kAbortKcGeneration, kGetKcLogprobs
    };

    CommandMode StringToCommandMode(std::string_view name);
}

#endif
