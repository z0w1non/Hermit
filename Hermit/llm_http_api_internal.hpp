#ifndef HERMIT_LLM_HTTP_API_INTERNAL_HPP
#define HERMIT_LLM_HTTP_API_INTERNAL_HPP

#include <string_view>

#include "config.hpp"
#include "filesystem.hpp"
#include "public_types.hpp"

namespace hermit::llm::internal
{
    enum class VllmTranscriptionEventResult
    {
        kIgnored,
        kCompleted,
        kTerminated,
        kError
    };

    void ValidateStyleBertVits2EditorRequest(const Config& cfg, const public_api::HttpRequestData& request);
    void ValidateStyleBertVits2EditorResponse(const Config& cfg, const public_api::HttpResponseData& response);
    bool IsTgAudioTranscriptionTarget(const Config& cfg);
    bool IsVllmAudioTarget(const Config& cfg);
    bool IsJsonResponseContentType(std::string_view content_type);
    bool IsEventStreamContentType(std::string_view content_type);
    void ValidateAudioJsonResponse(std::string_view body);
    void AddApiHeaders(const Config& cfg, public_api::HttpRequestData& request);
    VllmTranscriptionEventResult ValidateVllmTranscriptionEvent(std::string_view event_block, bool strict = false);
    bool IsTgBillingUsageTarget(const Config& cfg);
    public_api::HttpStreamResponseData StreamOpenAiChatCompletionRequest(const public_api::HttpRequestData& request,
        const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler,
        bool include_usage, bool continuous_usage_stats);
    std::string StreamOpenAiCompletionRequest(const public_api::HttpRequestData& request,
        const public_api::HttpStreamExecutor& executor);
    public_api::HttpRequestData BuildApiRequestData(const Config& cfg, const filesystem::FileReader& reader,
        std::string_view method_override = {}, std::string_view path_override = {},
        std::string_view content_type_override = {}, bool validate_backend_body = true);
    public_api::HttpRequestData BuildEmbeddingRequest(const Config& cfg);
    public_api::HttpRequestData BuildTokenizeRequest(const Config& cfg);
    public_api::HttpRequestData BuildDetokenizeRequest(const Config& cfg);
    public_api::HttpRequestData BuildOllamaModelActionRequest(const Config& cfg);
    public_api::HttpRequestData BuildLmStudioModelActionRequest(const Config& cfg);
    public_api::HttpRequestData BuildLlamaCppModelActionRequest(const Config& cfg);
}

#endif
