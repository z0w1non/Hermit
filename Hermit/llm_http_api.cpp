#include <filesystem>
#include <ios>
#include <stdexcept>
#include <string>
#include <string_view>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "generation_json_internal.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    namespace llm
    {
        using internal::BuildApiRequestData;
        using internal::IsTgAudioTranscriptionTarget;
        using internal::IsTgBillingUsageTarget;
        using internal::IsVllmAudioTarget;
        using internal::IsJsonResponseContentType;
        using internal::ValidateAudioJsonResponse;

        public_api::HttpResponseData MakeApiRequest(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            return MakeApiRequest(cfg, executor, [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            });
        }

        public_api::HttpResponseData MakeApiRequest(const Config& cfg, const public_api::HttpExecutor& executor,
            const filesystem::FileReader& reader)
        {
            const public_api::HttpRequestData request{ BuildApiRequestData(cfg, reader) };
            internal::ValidateStyleBertVits2EditorRequest(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            internal::ValidateStyleBertVits2EditorResponse(cfg, response);
            if (IsVllmAudioTarget(cfg) && IsJsonResponseContentType(response.content_type))
                ValidateAudioJsonResponse(response.body);
            if (IsTgAudioTranscriptionTarget(cfg))
            {
                const nlohmann::json response_json = internal::ParseResponseJson(response.body);
                if (!response_json.is_object() || !response_json.contains("text") || !response_json.at("text").is_string())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI audio transcription response must contain string text" });
                }
            }
            if (IsTgBillingUsageTarget(cfg))
            {
                const nlohmann::json response_json = internal::ParseResponseJson(response.body);
                if (!response_json.is_object() || !response_json.contains("total_usage")
                    || !response_json.at("total_usage").is_number())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI billing usage response must contain numeric total_usage" });
                }
            }
            return response;
        }

    } // namespace llm
} // namespace hermit
