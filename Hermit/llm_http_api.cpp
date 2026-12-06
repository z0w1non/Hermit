#include <array>
#include <cmath>

#include <filesystem>
#include <ios>
#include <stdexcept>
#include <string>
#include <string_view>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_adapter.hpp"

namespace hermit
{
    namespace llm
    {
        namespace
        {
            using Json = nlohmann::json;

            std::string_view GetApiPath(std::string_view target)
            {
                return target.substr(0, target.find('?'));
            }

            void RequireJsonString(const Json& response, std::string_view path)
            {
                if (!response.is_string())
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor " + std::string{ path }
                        + " response must be a JSON string" };
                }
            }

            void ValidateEditorMoraToneResponse(const Json& response)
            {
                if (!response.is_array())
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor /api/g2p response must be an array" };
                }
                for (const Json& entry : response)
                {
                    if (!entry.is_object() || !entry.contains("mora") || !entry.at("mora").is_string()
                        || !entry.contains("tone") || !entry.at("tone").is_number_integer())
                    {
                        throw std::invalid_argument{ "Style-Bert-VITS2 Editor /api/g2p entries require string mora and integer tone" };
                    }
                }
            }

            void ValidateEditorModelsResponse(const Json& response)
            {
                if (!response.is_array())
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor /api/models_info response must be an array" };
                }
                for (const Json& model : response)
                {
                    if (!model.is_object())
                    {
                        throw std::invalid_argument{ "Style-Bert-VITS2 Editor /api/models_info entries must be objects" };
                    }
                    if (!model.contains("name") || !model.at("name").is_string())
                    {
                        throw std::invalid_argument{ "Style-Bert-VITS2 Editor model info requires string name" };
                    }
                    for (const std::string_view field : { "files", "styles", "speakers" })
                    {
                        if (!model.contains(field) || !model.at(field).is_array())
                        {
                            throw std::invalid_argument{ "Style-Bert-VITS2 Editor model info requires array '"
                                + std::string{ field } + "'" };
                        }
                        for (const Json& item : model.at(field))
                        {
                            if (!item.is_string())
                            {
                                throw std::invalid_argument{ "Style-Bert-VITS2 Editor model info '"
                                    + std::string{ field } + "' entries must be strings" };
                            }
                        }
                    }
                }
            }

            bool IsCanonicalUuid(std::string_view value)
            {
                if (value.size() != 36) return false;
                for (size_t index{}; index < value.size(); ++index)
                {
                    if (index == 8 || index == 13 || index == 18 || index == 23)
                    {
                        if (value[index] != '-') return false;
                        continue;
                    }
                    const char character{ value[index] };
                    if (!((character >= '0' && character <= '9') || (character >= 'a' && character <= 'f')))
                        return false;
                }
                return true;
            }

            void ValidateEditorUserDictionaryResponse(const Json& response)
            {
                if (!response.is_object())
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor /api/user_dict response must be an object" };
                constexpr std::array<std::string_view, 11> string_fields{
                    "surface", "part_of_speech", "part_of_speech_detail_1", "part_of_speech_detail_2",
                    "part_of_speech_detail_3", "inflectional_type", "inflectional_form", "stem", "yomi",
                    "pronunciation", "accent_associative_rule"
                };
                for (const auto& [uuid, word] : response.items())
                {
                    if (!IsCanonicalUuid(uuid))
                        throw std::invalid_argument{ "Style-Bert-VITS2 Editor /api/user_dict keys must be UUIDs" };
                    if (!word.is_object())
                        throw std::invalid_argument{ "Style-Bert-VITS2 Editor user dictionary entries must be objects" };
                    for (const std::string_view field : string_fields)
                    {
                        if (!word.contains(field) || !word.at(field).is_string())
                            throw std::invalid_argument{ "Style-Bert-VITS2 Editor user dictionary entry requires string '"
                                + std::string{ field } + "'" };
                    }
                    for (const std::string_view field : { "priority", "context_id", "accent_type", "mora_count" })
                    {
                        if (!word.contains(field) || !word.at(field).is_number_integer())
                            throw std::invalid_argument{ "Style-Bert-VITS2 Editor user dictionary entry requires integer '"
                                + std::string{ field } + "'" };
                    }
                    if (word.at("priority").get<int>() < 0 || word.at("priority").get<int>() > 10
                        || word.at("accent_type").get<int>() < 0 || word.at("mora_count").get<int>() < 0
                        || word.at("accent_type").get<int>() > word.at("mora_count").get<int>())
                    {
                        throw std::invalid_argument{ "Style-Bert-VITS2 Editor user dictionary numeric fields are out of range" };
                    }
                }
            }

            const Json& RequireEditorObjectField(const Json& request, std::string_view field, bool require_object = false)
            {
                if (!request.is_object() || !request.contains(field)
                    || (require_object ? !request.at(field).is_object() : !request.at(field).is_string()))
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor request requires "
                        + std::string{ require_object ? "object '" : "string '" } + std::string{ field } + "'" };
                }
                return request.at(field);
            }

            void ValidateEditorTextRequest(const Json& request)
            {
                RequireEditorObjectField(request, "text");
            }

            void ValidateEditorSynthesisRequest(const Json& request, bool validate_silence_after)
            {
                RequireEditorObjectField(request, "model");
                RequireEditorObjectField(request, "modelFile");
                RequireEditorObjectField(request, "text");
                if (!request.is_object() || !request.contains("moraToneList") || !request.at("moraToneList").is_array())
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor synthesis request requires array 'moraToneList'" };
                }
                for (const Json& mora_tone : request.at("moraToneList"))
                {
                    if (!mora_tone.is_object() || !mora_tone.contains("mora") || !mora_tone.at("mora").is_string()
                        || !mora_tone.contains("tone") || !mora_tone.at("tone").is_number_integer()
                        || (mora_tone.at("tone") != 0 && mora_tone.at("tone") != 1))
                    {
                        throw std::invalid_argument{ "Style-Bert-VITS2 Editor moraToneList entries require string mora and tone 0 or 1" };
                    }
                }

                constexpr std::array<std::string_view, 3> string_fields{ "style", "assistText", "speaker" };
                for (const std::string_view field : string_fields)
                {
                    if (request.contains(field) && !request.at(field).is_string()
                        && !(field == "speaker" && request.at(field).is_null()))
                    {
                        throw std::invalid_argument{ "Style-Bert-VITS2 Editor synthesis field '" + std::string{ field }
                            + "' must be a string" };
                    }
                }
                constexpr std::array<std::string_view, 9> numeric_fields{ "styleWeight", "assistTextWeight", "speed", "noise",
                    "noisew", "sdpRatio", "silenceAfter", "pitchScale", "intonationScale" };
                for (const std::string_view field : numeric_fields)
                {
                    if (request.contains(field) && (!request.at(field).is_number()
                        || !std::isfinite(request.at(field).get<double>())))
                    {
                        throw std::invalid_argument{ "Style-Bert-VITS2 Editor synthesis field '" + std::string{ field }
                            + "' must be a finite number" };
                    }
                }
                if (request.contains("speed") && request.at("speed").get<double>() <= 0.0)
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor synthesis speed must be greater than zero" };
                if (validate_silence_after && request.contains("silenceAfter") && request.at("silenceAfter").get<double>() < 0.0)
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor synthesis silenceAfter must be non-negative" };
                if (request.contains("language") && (!request.at("language").is_string()
                    || (request.at("language") != "JP" && request.at("language") != "EN" && request.at("language") != "ZH")))
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor synthesis language must be JP, EN, or ZH" };
                }
            }

            void ValidateEditorUserDictionaryRequest(const Json& request)
            {
                RequireEditorObjectField(request, "surface");
                RequireEditorObjectField(request, "pronunciation");
                if (!request.is_object() || !request.contains("accent_type") || !request.at("accent_type").is_number_integer()
                    || (request.contains("priority") && !request.at("priority").is_number_integer()))
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor user dictionary request requires integer accent_type and optional integer priority" };
                }
                if (request.at("accent_type").get<int>() < 0
                    || (request.contains("priority")
                        && (request.at("priority").get<int>() < 0 || request.at("priority").get<int>() > 10)))
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor user dictionary accent_type must be non-negative and priority must be between 0 and 10" };
                }
            }

            void ValidateStyleBertVits2EditorRequest(const Config& cfg, const public_api::HttpRequestData& request)
            {
                if (cfg.llm.backend_name != "style-bert-vits2") return;
                const std::string_view path{ GetApiPath(request.target) };
                if (path == "/api/version" || path == "/api/models_info" || path == "/api/user_dict")
                {
                    if (request.method != public_api::HttpMethod::kGet)
                        throw std::invalid_argument{ "Style-Bert-VITS2 Editor read route requires GET" };
                    return;
                }
                if (path != "/api/g2p" && path != "/api/normalize" && path != "/api/synthesis"
                    && path != "/api/multi_synthesis" && path != "/api/user_dict_word"
                    && !path.starts_with("/api/user_dict_word/")) return;

                const bool dictionary_path{ path == "/api/user_dict_word" || path.starts_with("/api/user_dict_word/") };
                if (dictionary_path && path != "/api/user_dict_word"
                    && !IsCanonicalUuid(path.substr(std::string_view{ "/api/user_dict_word/" }.size())))
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor user dictionary path requires a canonical UUID" };
                }
                const bool delete_request{ dictionary_path && request.method == public_api::HttpMethod::kDelete };
                const bool expected_method{ (path == "/api/g2p" || path == "/api/normalize" || path == "/api/synthesis"
                        || path == "/api/multi_synthesis" || path == "/api/user_dict_word")
                        ? request.method == public_api::HttpMethod::kPost
                        : (path.starts_with("/api/user_dict_word/") && request.method == public_api::HttpMethod::kPut)
                            || delete_request };
                if (!expected_method)
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor route uses an unsupported HTTP method" };
                if (delete_request)
                {
                    if (!request.body.empty())
                        throw std::invalid_argument{ "Style-Bert-VITS2 Editor user dictionary DELETE must not include a request body" };
                    return;
                }

                const Json body = Json::parse(request.body);
                if (path == "/api/g2p" || path == "/api/normalize") ValidateEditorTextRequest(body);
                else if (path == "/api/synthesis") ValidateEditorSynthesisRequest(body, false);
                else if (path == "/api/multi_synthesis")
                {
                    if (!body.is_object() || !body.contains("lines") || !body.at("lines").is_array())
                        throw std::invalid_argument{ "Style-Bert-VITS2 Editor multi-synthesis request requires array 'lines'" };
                    const Json& lines{ body.at("lines") };
                    if (lines.empty())
                        throw std::invalid_argument{ "Style-Bert-VITS2 Editor multi-synthesis requires at least one line" };
                    for (std::size_t index{ 0 }; index < lines.size(); ++index)
                        ValidateEditorSynthesisRequest(lines.at(index), index + 1 < lines.size());
                }
                else ValidateEditorUserDictionaryRequest(body);
            }

            bool IsWavContentType(std::string_view content_type)
            {
                constexpr std::string_view wav_type{ "audio/wav" };
                if (content_type.size() < wav_type.size()) return false;
                for (size_t index{}; index < wav_type.size(); ++index)
                {
                    char value{ content_type[index] };
                    if (value >= 'A' && value <= 'Z') value = static_cast<char>(value - 'A' + 'a');
                    if (value != wav_type[index]) return false;
                }
                return content_type.size() == wav_type.size() || content_type[wav_type.size()] == ';';
            }

            bool HasWavSignature(std::string_view body)
            {
                if (body.size() < 12 || body.substr(8, 4) != "WAVE") return false;
                const std::string_view container{ body.substr(0, 4) };
                return container == "RIFF" || container == "RIFX" || container == "RF64" || container == "BW64";
            }

            void ValidateEditorWavResponse(const public_api::HttpResponseData& response, std::string_view path)
            {
                if (!IsWavContentType(response.content_type) || !HasWavSignature(response.body))
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor " + std::string{ path }
                        + " response must contain audio/wav RIFF/WAVE data" };
                }
            }

            void ValidateEditorUserDictionaryResponse(const Config& cfg, const public_api::HttpResponseData& response)
            {
                const std::string_view path{ GetApiPath(cfg.llm.api_path) };
                constexpr std::string_view word_path{ "/api/user_dict_word" };
                if (cfg.llm.backend_name != "style-bert-vits2" || !path.starts_with(word_path)) return;

                const bool create{ path == word_path && cfg.llm.api_method == "POST" };
                const bool update_or_delete{ path.size() > word_path.size()
                    && path[word_path.size()] == '/' && (cfg.llm.api_method == "PUT" || cfg.llm.api_method == "DELETE") };
                if (!create && !update_or_delete) return;

                const Json body = Json::parse(response.body);
                const int expected_status{ create ? 201 : 200 };
                if (response.status_code != expected_status || !body.is_object() || !body.contains("uuid")
                    || !body.at("uuid").is_string() || !IsCanonicalUuid(body.at("uuid").get<std::string>()))
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor user dictionary response requires status "
                        + std::to_string(expected_status) + " and a canonical UUID string" };
                }
                if (update_or_delete && body.at("uuid").get<std::string>() != path.substr(word_path.size() + 1))
                {
                    throw std::invalid_argument{ "Style-Bert-VITS2 Editor user dictionary response uuid must match path" };
                }
            }

            void ValidateStyleBertVits2EditorResponse(const Config& cfg, const public_api::HttpResponseData& response)
            {
                if (cfg.llm.backend_name != "style-bert-vits2") return;
                const std::string_view path{ GetApiPath(cfg.llm.api_path) };
                if (path == "/api/synthesis" || path == "/api/multi_synthesis")
                {
                    ValidateEditorWavResponse(response, path);
                    return;
                }
                ValidateEditorUserDictionaryResponse(cfg, response);
                if (cfg.llm.backend_name == "style-bert-vits2" && path == "/api/user_dict")
                {
                    ValidateEditorUserDictionaryResponse(Json::parse(response.body));
                    return;
                }
                if (path != "/api/version" && path != "/api/g2p" && path != "/api/normalize"
                    && path != "/api/models_info") return;

                const Json response_body = Json::parse(response.body);
                if (path == "/api/version" || path == "/api/normalize")
                {
                    RequireJsonString(response_body, path);
                }
                else if (path == "/api/g2p")
                {
                    ValidateEditorMoraToneResponse(response_body);
                }
                else
                {
                    ValidateEditorModelsResponse(response_body);
                }
            }
        }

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
            ValidateStyleBertVits2EditorRequest(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            ValidateStyleBertVits2EditorResponse(cfg, response);
            if (IsVllmAudioTarget(cfg) && IsJsonResponseContentType(response.content_type))
                ValidateAudioJsonResponse(response.body);
            if (IsTgAudioTranscriptionTarget(cfg))
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("text") || !response_json.at("text").is_string())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI audio transcription response must contain string text" });
                }
            }
            if (IsTgBillingUsageTarget(cfg))
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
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
