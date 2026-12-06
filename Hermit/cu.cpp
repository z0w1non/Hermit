#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <ios>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/beast/http.hpp>
#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "errors.hpp"
#include "filesystem.hpp"
#include "generation.hpp"
#include "http.hpp"
#include "log.hpp"
#include "public_http_adapter.hpp"
#include "string_utils.hpp"
#include "tcp.hpp"

namespace hermit
{
    namespace cu
    {
        namespace
        {
            bool IsSafeUserdataPath(std::string_view path, bool allow_empty = false)
            {
                if (path.empty()) return allow_empty;
                if (path.front() == '/' || path.front() == '\\' || path.find('\\') != std::string_view::npos
                    || path.find(':') != std::string_view::npos || path.find('%') != std::string_view::npos)
                {
                    return false;
                }
                std::size_t segment_start{};
                while (segment_start <= path.size())
                {
                    const std::size_t separator{ path.find('/', segment_start) };
                    const std::string_view segment{ path.substr(segment_start,
                        separator == std::string_view::npos ? path.size() - segment_start : separator - segment_start) };
                    if (segment.empty() || segment == "." || segment == "..") return false;
                    if (separator == std::string_view::npos) break;
                    segment_start = separator + 1;
                }
                return true;
            }

            bool IsSafeComfyUserId(std::string_view user_id)
            {
                return !user_id.empty() && std::all_of(user_id.begin(), user_id.end(), [](unsigned char character)
                {
                    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                        || (character >= '0' && character <= '9') || character == '-' || character == '_';
                });
            }

            bool IsCanonicalComfyUuid(std::string_view value)
            {
                return value.size() == 36 && std::all_of(value.begin(), value.end(), [position = std::size_t{}](char character) mutable
                {
                    const bool separator{ position == 8 || position == 13 || position == 18 || position == 23 };
                    const bool valid{ separator ? character == '-' : (character >= '0' && character <= '9')
                        || (character >= 'a' && character <= 'f') || (character >= 'A' && character <= 'F') };
                    ++position;
                    return valid;
                });
            }

            bool EqualComfyUuid(std::string_view left, std::string_view right)
            {
                return left.size() == right.size() && std::equal(left.begin(), left.end(), right.begin(), [](unsigned char left_character, unsigned char right_character)
                {
                    return std::tolower(left_character) == std::tolower(right_character);
                });
            }

            bool IsSafeComfyExportName(std::string_view value)
            {
                return value.size() > 4 && value.ends_with(".zip")
                    && std::all_of(value.begin(), value.end() - 4, [](unsigned char character)
                    {
                        return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                            || (character >= '0' && character <= '9') || character == '_' || character == '-';
                    });
            }

            std::string NormalizeAssetHash(std::string hash)
            {
                const auto is_space = [](unsigned char character) { return std::isspace(character) != 0; };
                hash.erase(hash.begin(), std::find_if_not(hash.begin(), hash.end(), is_space));
                hash.erase(std::find_if_not(hash.rbegin(), hash.rend(), is_space).base(), hash.end());
                std::transform(hash.begin(), hash.end(), hash.begin(), [](unsigned char character)
                    { return static_cast<char>(std::tolower(character)); });
                if (hash.size() != 71 || hash.compare(0, 7, "blake3:") != 0
                    || !std::all_of(hash.begin() + 7, hash.end(), [](unsigned char character)
                        { return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f'); }))
                    throw std::invalid_argument{ "ComfyUI asset hash must be blake3 followed by 64 hexadecimal digits" };
                return hash;
            }

            bool IsSafeApiPath(std::string_view target)
            {
                if (target.empty() || target.front() != '/' || target.starts_with("//") || target.find('#') != std::string_view::npos
                    || target.find('\\') != std::string_view::npos
                    || std::any_of(target.begin(), target.end(), [](unsigned char character)
                        { return character <= 0x20 || character == 0x7f; }))
                {
                    return false;
                }
                const std::string_view path{ target.substr(0, target.find('?')) };
                const std::string decoded_path{ boost::urls::pct_string_view{ path }.decode() };
                std::size_t segment_start{};
                while (segment_start <= decoded_path.size())
                {
                    const std::size_t segment_end{ decoded_path.find('/', segment_start) };
                    const std::string_view segment{ decoded_path.data() + segment_start,
                        (segment_end == std::string::npos ? decoded_path.size() : segment_end) - segment_start };
                    if (segment == "." || segment == "..") return false;
                    if (segment_end == std::string::npos) break;
                    segment_start = segment_end + 1;
                }
                return true;
            }

            void AddComfyApiHeaders(const Config& cfg, public_api::HttpRequestData& request)
            {
                if (cfg.http_headers.empty()) return;
                const nlohmann::json headers = nlohmann::json::parse(cfg.http_headers);
                if (!headers.is_object()) throw std::invalid_argument{ "comfyui request headers must be a JSON object" };
                const std::string token_characters{ "!#$%&'*+-.^_`|~" };
                for (const auto& [name, value] : headers.items())
                {
                    const bool valid_name{ !name.empty() && std::all_of(name.begin(), name.end(), [&](unsigned char character)
                    {
                        return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                            || (character >= '0' && character <= '9')
                            || token_characters.find(static_cast<char>(character)) != std::string::npos;
                    }) };
                    std::string normalized_name{ name };
                    std::transform(normalized_name.begin(), normalized_name.end(), normalized_name.begin(), [](unsigned char character)
                    {
                        return static_cast<char>(std::tolower(character));
                    });
                    if (!valid_name || !value.is_string() || normalized_name == "host" || normalized_name == "content-length"
                        || normalized_name == "transfer-encoding" || normalized_name == "connection"
                        || normalized_name == "content-type" || normalized_name == "comfy-user")
                    {
                        throw std::invalid_argument{ "comfyui request contains a reserved or non-string header" };
                    }
                    const std::string header_value{ value.get<std::string>() };
                    if (std::any_of(header_value.begin(), header_value.end(), [](unsigned char character)
                        { return (character < 0x20 && character != '\t') || character == 0x7f; }))
                    {
                        throw std::invalid_argument{ "comfyui request header contains an invalid control character" };
                    }
                    request.headers.emplace(name, header_value);
                }
            }
        }

        std::string GenerateBoundary()
        {
            static thread_local std::mt19937_64 generator{ std::random_device{}() };
            std::ostringstream oss;
            oss << std::hex << std::setfill('0');
            oss << std::setw(sizeof(std::uint64_t) * 2) << generator()
                << std::setw(sizeof(std::uint64_t) * 2) << generator()
                << std::setw(sizeof(std::uint64_t) * 2) << generator()
                << std::setw(sizeof(std::uint64_t) * 2) << generator();
            return oss.str();
        }

        std::string MakeImageBody(std::string_view image_data, std::string_view filename, std::string_view boundary, bool overwrite)
        {
            nlohmann::json fields = nlohmann::json::object();
            if (overwrite) fields["overwrite"] = "true";
            return MakeImageBody(image_data, filename, boundary, fields);
        }

        namespace
        {
            std::string MakeAssetBody(std::string_view file_data, std::string_view filename, std::string_view boundary,
                const nlohmann::json& fields)
            {
                if (!fields.is_object()) throw std::invalid_argument{ "ComfyUI asset options must be a JSON object" };
                std::string escaped_filename;
                for (const char character : filename)
                {
                    if (character == '\r' || character == '\n' || character == '\0'
                        || static_cast<unsigned char>(character) < 0x20 || static_cast<unsigned char>(character) == 0x7F)
                        throw std::invalid_argument{ "ComfyUI asset filename contains a control character" };
                    if (character == '\\' || character == '"') escaped_filename += '\\';
                    escaped_filename += character;
                }
                static const std::vector<std::string> allowed_fields{ "name", "tags", "user_metadata", "hash", "mime_type", "preview_id" };
                std::vector<std::string> normalized_tags;
                const auto contains_control = [](std::string_view value)
                {
                    return std::any_of(value.begin(), value.end(), [](unsigned char character)
                        { return character < 0x20 || character == 0x7F; });
                };
                for (const auto& [key, value] : fields.items())
                {
                    if (std::find(allowed_fields.begin(), allowed_fields.end(), key) == allowed_fields.end())
                        throw std::invalid_argument{ "Unsupported ComfyUI asset field: " + key };
                    if (key == "tags")
                    {
                        if (!value.is_array() || std::any_of(value.begin(), value.end(), [](const auto& tag) { return !tag.is_string(); }))
                            throw std::invalid_argument{ "ComfyUI asset tags must be an array of strings" };
                        for (const auto& tag : value)
                        {
                            std::string normalized_tag{ tag.get<std::string>() };
                            const auto first_non_space{ std::find_if_not(normalized_tag.begin(), normalized_tag.end(), [](unsigned char character)
                            {
                                return std::isspace(character) != 0;
                            }) };
                            const auto last_non_space{ std::find_if_not(normalized_tag.rbegin(), normalized_tag.rend(), [](unsigned char character)
                            {
                                return std::isspace(character) != 0;
                            }).base() };
                            normalized_tag = first_non_space < last_non_space
                                ? std::string{ first_non_space, last_non_space } : std::string{};
                            if (contains_control(normalized_tag))
                                throw std::invalid_argument{ "ComfyUI asset tags must be non-empty and contain no control characters" };
                            if (!normalized_tag.empty() && std::find(normalized_tags.begin(), normalized_tags.end(), normalized_tag) == normalized_tags.end())
                                normalized_tags.push_back(std::move(normalized_tag));
                        }
                    }
                    else if (key == "user_metadata")
                    {
                        if (!value.is_object()) throw std::invalid_argument{ "ComfyUI asset user_metadata must be a JSON object" };
                    }
                    else if (!value.is_string() || value.get<std::string>().empty())
                        throw std::invalid_argument{ "ComfyUI asset name, hash, mime_type, and preview_id must be non-empty strings" };
                    else if (contains_control(value.get<std::string>()))
                        throw std::invalid_argument{ "ComfyUI asset fields must not contain control characters" };
                }
                if (fields.contains("tags"))
                {
                    std::vector<std::string> destinations;
                    std::size_t model_type_count{};
                    for (const std::string& tag : normalized_tags)
                    {
                        if (tag == "preview") throw std::invalid_argument{ "ComfyUI asset preview tag is reserved" };
                        if ((tag == "input" || tag == "models" || tag == "output")
                            && std::find(destinations.begin(), destinations.end(), tag) == destinations.end()) destinations.push_back(tag);
                        if (tag.starts_with("model_type:") && tag.size() > 11) ++model_type_count;
                    }
                    const bool models_destination{ std::find(destinations.begin(), destinations.end(), "models") != destinations.end() };
                    if (destinations.size() != 1 || (models_destination && model_type_count != 1)
                        || (!models_destination && model_type_count != 0))
                    {
                        throw std::invalid_argument{ "ComfyUI asset tags require exactly one destination; models also require one model_type:<folder> tag" };
                    }
                }
                else throw std::invalid_argument{ "ComfyUI asset tags must include exactly one of input, models, or output" };
                if (filename.empty() && (!fields.contains("hash") || !fields.at("hash").is_string()))
                    throw std::invalid_argument{ "ComfyUI asset upload requires a file or --comfyui-api-options hash" };
                std::string body;
                const auto add_part = [&body, boundary](std::string_view name, std::string_view value)
                {
                    body += "--"; body += boundary; body += "\r\nContent-Disposition: form-data; name=\"";
                    body += name; body += "\"\r\n\r\n"; body += value; body += "\r\n";
                };
                if (!filename.empty())
                {
                    if (file_data.empty()) throw std::invalid_argument{ "ComfyUI asset upload file must not be empty" };
                    body += "--"; body += boundary; body += "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"";
                    body += escaped_filename; body += "\"\r\nContent-Type: application/octet-stream\r\n\r\n";
                    body += file_data; body += "\r\n";
                }
                for (const std::string key : { "name", "tags", "user_metadata", "hash", "mime_type", "preview_id" })
                {
                    if (!fields.contains(key)) continue;
                    const auto& value{ fields.at(key) };
                    if (key == "tags") for (const std::string& tag : normalized_tags) add_part(key, tag);
                    else add_part(key, value.is_string() ? value.get<std::string>() : value.dump());
                }
                body += "--"; body += boundary; body += "--\r\n";
                return body;
            }

            void ValidateAssetListResponse(const public_api::HttpResponseData& response)
            {
                const nlohmann::json result = nlohmann::json::parse(response.body);
                if (response.status_code != 200 || !result.is_object() || !result.contains("assets") || !result.at("assets").is_array()
                    || !result.contains("total") || !result.at("total").is_number_integer() || result.at("total") < 0
                    || !result.contains("has_more") || !result.at("has_more").is_boolean()
                    || (result.contains("next_cursor") && !result.at("next_cursor").is_null() && !result.at("next_cursor").is_string()))
                {
                    throw std::runtime_error{ "ComfyUI asset list returned an invalid AssetsList response" };
                }
                for (const nlohmann::json& asset : result.at("assets"))
                {
                    if (!asset.is_object() || !asset.contains("id") || !asset.at("id").is_string()
                        || asset.at("id").get_ref<const std::string&>().empty() || !asset.contains("name")
                        || !asset.at("name").is_string() || !asset.contains("created_at") || !asset.at("created_at").is_string()
                        || !asset.contains("updated_at") || !asset.at("updated_at").is_string()
                        || !asset.contains("tags") || !asset.at("tags").is_array()
                        || std::any_of(asset.at("tags").begin(), asset.at("tags").end(), [](const auto& tag) { return !tag.is_string(); })
                        || !asset.contains("user_metadata") || !asset.at("user_metadata").is_object()
                        || (asset.contains("size") && !asset.at("size").is_null()
                            && (!asset.at("size").is_number_integer() || asset.at("size") < 0))
                        || (asset.contains("is_immutable") && !asset.at("is_immutable").is_boolean()))
                    {
                        throw std::runtime_error{ "ComfyUI asset list contains an invalid Asset record" };
                    }
                    for (const std::string field : { "hash", "loader_path", "display_name", "asset_hash", "mime_type",
                        "preview_url", "preview_id", "job_id", "prompt_id", "last_access_time" })
                    {
                        if (asset.contains(field) && !asset.at(field).is_null() && !asset.at(field).is_string())
                            throw std::runtime_error{ "ComfyUI asset list contains an invalid optional string field" };
                    }
                    if (asset.contains("metadata") && !asset.at("metadata").is_null() && !asset.at("metadata").is_object())
                        throw std::runtime_error{ "ComfyUI asset list contains invalid metadata" };
                }
            }
            void ValidateAssetTagsResponse(const public_api::HttpResponseData& response)
            {
                const nlohmann::json result = nlohmann::json::parse(response.body);
                if (response.status_code != 200 || !result.is_object() || !result.contains("tags") || !result.at("tags").is_array()
                    || !result.contains("total") || !result.at("total").is_number_integer() || result.at("total") < 0
                    || !result.contains("has_more") || !result.at("has_more").is_boolean())
                    throw std::runtime_error{ "ComfyUI asset tags returned an invalid TagsList response" };
                for (const auto& tag : result.at("tags"))
                {
                    if (!tag.is_object() || !tag.contains("name") || !tag.at("name").is_string()
                        || tag.at("name").get_ref<const std::string&>().empty()
                        || !tag.contains("count") || !tag.at("count").is_number_integer() || tag.at("count") < 0)
                        throw std::runtime_error{ "ComfyUI asset tags contain an invalid TagUsage record" };
                }
            }
            void ValidateAssetTagHistogramResponse(const public_api::HttpResponseData& response)
            {
                const nlohmann::json result = nlohmann::json::parse(response.body);
                if (response.status_code != 200 || !result.is_object() || !result.contains("tag_counts")
                    || !result.at("tag_counts").is_object())
                    throw std::runtime_error{ "ComfyUI asset tag refinement returned an invalid TagHistogram response" };
                for (const auto& [tag, count] : result.at("tag_counts").items())
                {
                    if (tag.empty() || !count.is_number_integer() || count < 0)
                        throw std::runtime_error{ "ComfyUI asset tag refinement contains an invalid tag count" };
                }
            }
            void ValidateAssetTagMutationResponse(const public_api::HttpResponseData& response, bool removal)
            {
                const nlohmann::json result = nlohmann::json::parse(response.body);
                const std::vector<std::string> required_fields{ removal ? "removed" : "added",
                    removal ? "not_present" : "already_present", "total_tags" };
                const auto are_strings = [](const nlohmann::json& values)
                {
                    return values.is_array() && std::all_of(values.begin(), values.end(), [](const auto& value)
                        { return value.is_string(); });
                };
                if (response.status_code != 200 || !result.is_object()
                    || std::any_of(required_fields.begin(), required_fields.end(), [&](const std::string& field)
                        { return !result.contains(field) || !are_strings(result.at(field)); })
                    || (removal && (!result.contains("protected") || !are_strings(result.at("protected")))))
                    throw std::runtime_error{ "ComfyUI asset tag mutation returned an invalid response schema" };
            }
            void ValidateAssetResponse(const public_api::HttpResponseData& response)
            {
                const nlohmann::json asset = nlohmann::json::parse(response.body);
                if (response.status_code != 200 || !asset.is_object())
                    throw std::runtime_error{ "ComfyUI asset operation returned an invalid Asset response" };
                public_api::HttpResponseData list_response{ response };
                list_response.body = nlohmann::json::object({ { "assets", nlohmann::json::array({ asset }) },
                    { "total", 1 }, { "has_more", false } }).dump();
                ValidateAssetListResponse(list_response);
            }
            bool IsNonNegativeInteger(const nlohmann::json& value)
            {
                return value.is_number_integer() && value >= 0;
            }
            void ValidateAssetScanProgress(const nlohmann::json& progress, bool require_complete_fields)
            {
                if (!progress.is_object()) throw std::runtime_error{ "ComfyUI asset scan progress must be an object" };
                for (const std::string field : { "scanned", "total", "created", "skipped" })
                {
                    if (!progress.contains(field))
                    {
                        if (require_complete_fields) throw std::runtime_error{ "ComfyUI asset scan progress is missing a required field" };
                    }
                    else if (!IsNonNegativeInteger(progress.at(field)))
                        throw std::runtime_error{ "ComfyUI asset scan progress contains an invalid count" };
                }
            }
            void ValidateAssetSeedResponse(const public_api::HttpResponseData& response)
            {
                const nlohmann::json result = nlohmann::json::parse(response.body);
                if (!result.is_object() || !result.contains("status") || !result.at("status").is_string())
                    throw std::runtime_error{ "ComfyUI asset seed returned an invalid response" };
                const std::string& status{ result.at("status").get_ref<const std::string&>() };
                if (response.status_code == 202 && status == "started") return;
                if (response.status_code != 200 || status != "completed" || !result.contains("progress")
                    || !result.contains("errors") || !result.at("errors").is_array()
                    || std::any_of(result.at("errors").begin(), result.at("errors").end(), [](const auto& error) { return !error.is_string(); }))
                    throw std::runtime_error{ "ComfyUI asset seed returned an invalid completion response" };
                ValidateAssetScanProgress(result.at("progress"), true);
            }
            void ValidateAssetSeedStatusResponse(const public_api::HttpResponseData& response)
            {
                const nlohmann::json result = nlohmann::json::parse(response.body);
                if (response.status_code != 200 || !result.is_object() || !result.contains("state")
                    || !result.at("state").is_string() || result.at("state").get_ref<const std::string&>().empty()
                    || !result.contains("errors") || !result.at("errors").is_array()
                    || std::any_of(result.at("errors").begin(), result.at("errors").end(), [](const auto& error) { return !error.is_string(); })
                    || (result.contains("progress") && !result.at("progress").is_null() && !result.at("progress").is_object()))
                    throw std::runtime_error{ "ComfyUI asset seed status returned an invalid response" };
                if (result.contains("progress") && result.at("progress").is_object())
                    ValidateAssetScanProgress(result.at("progress"), false);
            }
            void ValidateAssetSeedCancelResponse(const public_api::HttpResponseData& response)
            {
                const nlohmann::json result = nlohmann::json::parse(response.body);
                if (response.status_code != 200 || !result.is_object() || !result.contains("status")
                    || !result.at("status").is_string() || (result.at("status") != "cancelling" && result.at("status") != "idle"))
                    throw std::runtime_error{ "ComfyUI asset seed cancel returned an invalid response" };
            }
            void ValidateAssetPruneResponse(const public_api::HttpResponseData& response)
            {
                const nlohmann::json result = nlohmann::json::parse(response.body);
                if (response.status_code != 200 || !result.is_object() || !result.contains("status")
                    || !result.at("status").is_string() || (result.at("status") != "completed" && result.at("status") != "cancelled")
                    || !result.contains("marked") || !IsNonNegativeInteger(result.at("marked")))
                    throw std::runtime_error{ "ComfyUI asset prune returned an invalid response" };
            }

            void ValidateAssetExportCreateResponse(const public_api::HttpResponseData& response)
            {
                const nlohmann::json result = nlohmann::json::parse(response.body);
                if (response.status_code != 202 || !result.is_object() || !result.contains("task_id")
                    || !result.at("task_id").is_string() || !IsCanonicalComfyUuid(result.at("task_id").get_ref<const std::string&>())
                    || !result.contains("status") || result.at("status") != "created"
                    || !result.contains("message") || !result.at("message").is_string())
                    throw std::runtime_error{ "ComfyUI asset export returned an invalid task response" };
            }

            void ValidateAssetExportTaskResponse(const public_api::HttpResponseData& response, std::string_view expected_task_id)
            {
                const nlohmann::json result = nlohmann::json::parse(response.body);
                if (response.status_code != 200 || !result.is_object() || !result.contains("id")
                    || !result.at("id").is_string() || !IsCanonicalComfyUuid(result.at("id").get_ref<const std::string&>())
                    || !EqualComfyUuid(result.at("id").get_ref<const std::string&>(), expected_task_id)
                    || !result.contains("task_name") || result.at("task_name") != "task:export"
                    || !result.contains("idempotency_key") || !result.at("idempotency_key").is_string()
                    || !result.contains("payload") || !result.at("payload").is_object()
                    || !result.contains("status") || !result.at("status").is_string()
                    || (result.at("status") != "created" && result.at("status") != "running"
                        && result.at("status") != "completed" && result.at("status") != "failed")
                    || !result.contains("create_time") || !result.at("create_time").is_string()
                    || !result.contains("update_time") || !result.at("update_time").is_string()
                    || (result.contains("result") && !result.at("result").is_object())
                    || (result.contains("error_message") && !result.at("error_message").is_string()))
                    throw std::runtime_error{ "ComfyUI asset export task returned an invalid response" };
            }

            void ValidateAssetExportUrlResponse(const public_api::HttpResponseData& response, std::string_view export_name)
            {
                const nlohmann::json result = nlohmann::json::parse(response.body);
                const std::string expected_url{ "/api/view?filename=" + std::string{ export_name } + "&type=temp&subfolder=exports" };
                if (response.status_code != 200 || !result.is_object() || !result.contains("url")
                    || !result.at("url").is_string() || result.at("url") != expected_url)
                    throw std::runtime_error{ "ComfyUI asset export URL returned an invalid response" };
            }
            nlohmann::json NormalizeAssetMutationTags(const nlohmann::json& value)
            {
                if (!value.is_array()) throw std::invalid_argument{ "ComfyUI asset tag mutation requires a tags array" };
                std::vector<std::string> tags;
                nlohmann::json normalized_tags = nlohmann::json::array();
                for (const auto& value_tag : value)
                {
                    if (!value_tag.is_string())
                        throw std::invalid_argument{ "ComfyUI asset tags must contain only strings" };
                    std::string tag{ value_tag.get<std::string>() };
                    const auto is_space = [](unsigned char character) { return std::isspace(character) != 0; };
                    tag.erase(tag.begin(), std::find_if_not(tag.begin(), tag.end(), is_space));
                    tag.erase(std::find_if_not(tag.rbegin(), tag.rend(), is_space).base(), tag.end());
                    if (tag.empty()) continue;
                    if (tag == "missing" || tag == "preview")
                        throw std::invalid_argument{ "ComfyUI asset tags cannot modify system-managed tags" };
                    if (std::find(tags.begin(), tags.end(), tag) == tags.end())
                    {
                        tags.push_back(std::move(tag));
                        normalized_tags.push_back(tags.back());
                    }
                }
                if (normalized_tags.empty()) throw std::invalid_argument{ "ComfyUI asset tag mutation requires at least one non-empty tag" };
                return normalized_tags;
            }
            void ValidateAssetCreatedResponse(const public_api::HttpResponseData& response, bool validate_created_status = true)
            {
                const nlohmann::json result = nlohmann::json::parse(response.body);
                if (!result.is_object() || !result.contains("id") || !result.at("id").is_string()
                    || result.at("id").get<std::string>().empty() || !result.contains("name")
                    || !result.at("name").is_string() || result.at("name").get<std::string>().empty()
                    || !result.contains("created_new") || !result.at("created_new").is_boolean()
                    || !result.contains("created_at") || !result.at("created_at").is_string()
                    || result.at("created_at").get<std::string>().empty() || !result.contains("updated_at")
                    || !result.at("updated_at").is_string() || result.at("updated_at").get<std::string>().empty()
                    || !result.contains("tags") || !result.at("tags").is_array()
                    || std::any_of(result.at("tags").begin(), result.at("tags").end(), [](const auto& tag) { return !tag.is_string(); })
                    || !result.contains("user_metadata") || !result.at("user_metadata").is_object())
                {
                    throw std::runtime_error{ "ComfyUI asset creation returned an invalid AssetCreated response" };
                }
                if ((!validate_created_status && response.status_code != 201)
                    || (validate_created_status && ((response.status_code == 201 && !result.at("created_new").get<bool>())
                        || (response.status_code == 200 && result.at("created_new").get<bool>()))))
                {
                    throw std::runtime_error{ "ComfyUI asset creation returned a status inconsistent with created_new" };
                }
            }
        }

        std::string MakeImageBody(std::string_view image_data, std::string_view filename, std::string_view boundary,
            const nlohmann::json& fields)
        {
            if (!fields.is_object()) throw std::invalid_argument{ "ComfyUI upload fields must be a JSON object" };
            std::string escaped_filename;
            escaped_filename.reserve(filename.size());
            for (const char character : filename)
            {
                if (character == '\r' || character == '\n' || character == '\0'
                    || static_cast<unsigned char>(character) < 0x20 || static_cast<unsigned char>(character) == 0x7F)
                {
                    throw std::invalid_argument{ "ComfyUI upload filename contains a control character" };
                }
                if (character == '\\' || character == '"') escaped_filename += '\\';
                escaped_filename += character;
            }

            std::string body;
            body.reserve(154 + image_data.size() + boundary.size() + filename.size());
            body += "--";
            body += boundary;
            body += "\r\nContent-Disposition: form-data; name=\"image\"; filename=\"";
            body += escaped_filename;
            body += "\"\r\nContent-Type: image/png\r\n\r\n";
            body += image_data;
            body += "\r\n";

            const std::vector<std::string> field_names{ "overwrite", "type", "subfolder", "original_ref" };
            for (const std::string& field_name : field_names)
            {
                if (!fields.contains(field_name)) continue;
                const nlohmann::json& value{ fields.at(field_name) };
                std::string field_value;
                if (field_name == "original_ref")
                {
                    if (!value.is_object()) throw std::invalid_argument{ "ComfyUI original_ref must be a JSON object" };
                    for (const auto& [reference_key, reference_value] : value.items())
                    {
                        if ((reference_key != "filename" && reference_key != "type" && reference_key != "subfolder")
                            || !reference_value.is_string())
                        {
                            throw std::invalid_argument{ "ComfyUI original_ref contains an unsupported or non-string field" };
                        }
                    }
                    field_value = value.dump();
                }
                else if (field_name == "overwrite")
                {
                    if (value.is_boolean()) field_value = value.get<bool>() ? "true" : "false";
                    else if (value.is_string()) field_value = value.get<std::string>();
                    else throw std::invalid_argument{ "ComfyUI upload overwrite must be a boolean or string" };
                }
                else
                {
                    if (!value.is_string()) throw std::invalid_argument{ "ComfyUI upload type and subfolder must be strings" };
                    field_value = value.get<std::string>();
                }
                body += "--";
                body += boundary;
                body += "\r\nContent-Disposition: form-data; name=\"";
                body += field_name;
                body += "\"\r\n\r\n";
                body += field_value;
                body += "\r\n";
            }

            for (const auto& [field_name, value] : fields.items())
            {
                if (std::find(field_names.begin(), field_names.end(), field_name) == field_names.end())
                {
                    throw std::invalid_argument{ "Unsupported ComfyUI upload field: " + field_name };
                }
            }
            body += "--";
            body += boundary;
            body += "--\r\n";
            return body;
        }

        std::string MakeImageContentType(std::string_view boundary)
        {
            std::string content_type;
            content_type.reserve(30 + boundary.size());
            content_type += "multipart/form-data; boundary=";
            content_type += boundary;
            return content_type;
        }

        std::string UploadImage(const Config& cfg, std::string_view image_path, bool overwrite)
        {
            Tcp transport;
            return UploadImage(cfg, image_path, overwrite,
                [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request)
                {
                    transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                    return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).PerformRequest(request);
                });
        }

        std::string UploadImage(const Config& cfg, std::string_view image_path, bool overwrite, const Tcp::RequestExecutor& executor)
        {
            const std::string_view host{ cfg.cu.host };
            const std::string_view port{ cfg.cu.port };
            const std::string_view target{ cfg.cu.upload_image_target };

            const std::string image_data{ filesystem::ReadBinaryFileToString(image_path, cfg) };
            const std::string filename{ std::filesystem::path{ image_path }.filename().string() };
            const std::string boundary{ GenerateBoundary() };

            const std::string body{ MakeImageBody(image_data, filename, boundary, overwrite) };
            const std::string content_type{ MakeImageContentType(boundary) };

            Tcp::Request request{ Tcp::MakePostJsonRequest(host, target, body) };
            request.set(boost::beast::http::field::content_type, content_type);
            request.prepare_payload();

            const Tcp::Response response{ executor(host, port, request) };
            Tcp::EnsureSuccess(response);
            nlohmann::json response_json = nlohmann::json::parse(response.body());

            return response_json.at("name").get<std::string>();
        }

        std::string UploadImage(const Config& cfg, std::string_view image_path, bool overwrite, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json fields{ { "overwrite", overwrite } };
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            const nlohmann::json response_json = nlohmann::json::parse(
                UploadFile(cfg, image_path, cfg.cu.upload_image_target, fields, executor, reader));
            return response_json.at("name").get<std::string>();
        }

        std::string UploadFile(const Config& cfg, std::string_view image_path, std::string_view target,
            const nlohmann::json& fields, const public_api::HttpExecutor& executor, const filesystem::FileReader& reader)
        {
            if (!executor || !reader) throw std::invalid_argument{ "ComfyUI upload executor and file reader are required" };
            const std::string image_data{ filesystem::ReadBinaryFileToString(image_path, cfg, reader) };
            const std::string filename{ std::filesystem::path{ image_path }.filename().string() };
            const std::string boundary{ GenerateBoundary() };
            const std::string body{ MakeImageBody(image_data, filename, boundary, fields) };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.cu.host, cfg.cu.port, target, body, std::move(options)) };
            request.content_type = MakeImageContentType(boundary);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return response.body;
        }

        void UploadImages(const Config& cfg, Context& ctx)
        {
            for (const std::string& key_value_pair : cfg.cu.upload_images)
            {
                const std::size_t separator_position{ key_value_pair.find('=') };
                if (separator_position != std::string::npos)
                {
                    const std::string variable_name{ key_value_pair.substr(0, separator_position) };
                    const std::string local_relative_path{ key_value_pair.substr(separator_position + 1) };
                    if (!variable_name.empty())
                    {
                        const std::string server_path{ UploadImage(cfg, local_relative_path) };
                        ctx.set(variable_name, server_path);
                        HERMIT_LOG(info) << "Successfully uploaded. (" << variable_name << "=" << server_path << ")";
                    }
                }
                else
                {
                    HERMIT_LOG(warning) << "Invalid upload images format: " << key_value_pair << ". Expected variable_name=local_path";
                }
            }
        }

        std::string ManageApi(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            return ManageApi(cfg, executor, reader);
        }

        std::string ManageApi(const Config& cfg, const public_api::HttpExecutor& executor, const filesystem::FileReader& reader)
        {
            public_api::HttpMethod method{ public_api::HttpMethod::kPost };
            std::string target;
            std::string raw_body;
            std::string multipart_content_type;
            nlohmann::json body = nlohmann::json::object();
            const bool generic_request{ cfg.cu.api_action == "request" };
            const bool settings_set{ cfg.cu.api_action == "settings-set" };
            if (!generic_request && !cfg.cu.api_options.empty())
            {
                body = nlohmann::json::parse(cfg.cu.api_options);
                if (!settings_set && !body.is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "--comfyui-api-options must be a JSON object" });
                }
            }

            if (generic_request)
            {
                if (cfg.cu.api_method == "GET") method = public_api::HttpMethod::kGet;
                else if (cfg.cu.api_method == "POST") method = public_api::HttpMethod::kPost;
                else if (cfg.cu.api_method == "PUT") method = public_api::HttpMethod::kPut;
                else if (cfg.cu.api_method == "PATCH") method = public_api::HttpMethod::kPatch;
                else if (cfg.cu.api_method == "DELETE") method = public_api::HttpMethod::kDelete;
                else if (cfg.cu.api_method == "HEAD") method = public_api::HttpMethod::kHead;
                else if (cfg.cu.api_method == "OPTIONS") method = public_api::HttpMethod::kOptions;
                else throw std::invalid_argument{ "comfyui request method must be GET, POST, PUT, PATCH, DELETE, HEAD, or OPTIONS" };
                target = cfg.cu.api_path;
                if (!IsSafeApiPath(target))
                {
                    throw std::invalid_argument{ "comfyui request path must be an absolute local path without traversal, fragment, or whitespace" };
                }
                if (!cfg.cu.api_body_file.empty() && !cfg.cu.api_options.empty())
                {
                    throw std::invalid_argument{ "comfyui request accepts either --comfyui-api-options or --comfyui-api-body-file, not both" };
                }
                if (!cfg.cu.api_body_file.empty())
                {
                    if (!reader) throw std::invalid_argument{ "comfyui request body file reader is required" };
                    const std::filesystem::path body_path{ filesystem::StringToPathByConfig(cfg.cu.api_body_file, cfg) };
                    raw_body = filesystem::ReadFileToString(body_path, std::ios::binary, reader);
                }
                else raw_body = cfg.cu.api_options;
                if (std::any_of(cfg.cu.api_content_type.begin(), cfg.cu.api_content_type.end(), [](unsigned char character)
                    { return character < 0x20 || character == 0x7f; }))
                {
                    throw std::invalid_argument{ "comfyui request Content-Type contains a control character" };
                }
            }
            else if (cfg.cu.api_action == "system-stats" || cfg.cu.api_action == "default-workflow"
                || cfg.cu.api_action == "prompt-status" || cfg.cu.api_action == "workflow-templates"
                || cfg.cu.api_action == "i18n" || cfg.cu.api_action == "web-ui")
            {
                if (!cfg.cu.api_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui system-stats and default-workflow do not accept --comfyui-api-options" });
                }
                method = public_api::HttpMethod::kGet;
                if (cfg.cu.api_action == "system-stats") target = "/system_stats";
                else if (cfg.cu.api_action == "default-workflow") target = "/default_workflow";
                else if (cfg.cu.api_action == "prompt-status") target = "/prompt";
                else if (cfg.cu.api_action == "workflow-templates") target = "/workflow_templates";
                else if (cfg.cu.api_action == "i18n") target = "/i18n";
                else target = "/";
            }
            else if (cfg.cu.api_action == "template-file")
            {
                const std::string_view path{ cfg.cu.api_template_path };
                const std::size_t separator{ path.find('/') };
                if (!IsSafeUserdataPath(path) || separator == std::string_view::npos || separator + 1 >= path.size())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui template-file requires --comfyui-template-path module/relative-file without traversal" });
                }
                boost::urls::url url{};
                url.set_path("/");
                url.segments().push_back("api");
                url.segments().push_back("workflow_templates");
                std::size_t segment_start{};
                while (segment_start < path.size())
                {
                    const std::size_t segment_end{ path.find('/', segment_start) };
                    url.segments().push_back(path.substr(segment_start,
                        segment_end == std::string_view::npos ? path.size() - segment_start : segment_end - segment_start));
                    if (segment_end == std::string_view::npos) break;
                    segment_start = segment_end + 1;
                }
                method = public_api::HttpMethod::kGet;
                target = url.encoded_path();
            }
            else if (cfg.cu.api_action == "users")
            {
                if (!body.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui users does not accept --comfyui-api-options" });
                }
                method = public_api::HttpMethod::kGet;
                target = "/users";
            }
            else if (cfg.cu.api_action == "user-create")
            {
                if (!body.contains("username") || body.size() != 1 || !body.at("username").is_string()
                    || body.at("username").get<std::string>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui user-create requires --comfyui-api-options username as a non-empty string" });
                }
                target = "/users";
            }
            else if (cfg.cu.api_action == "settings-get" || settings_set)
            {
                boost::urls::url url{};
                url.set_path("/");
                url.segments().push_back("settings");
                if (!cfg.cu.api_setting_id.empty()) url.segments().push_back(cfg.cu.api_setting_id);
                target = url.encoded_path();
                if (cfg.cu.api_action == "settings-get")
                {
                    if (!cfg.cu.api_options.empty())
                        throw std::invalid_argument{ "comfyui settings-get does not accept --comfyui-api-options" };
                    method = public_api::HttpMethod::kGet;
                }
                else
                {
                    if (cfg.cu.api_setting_id.empty() && !body.is_object())
                        throw std::invalid_argument{ "comfyui settings-set without --comfyui-setting-id requires a JSON object" };
                    method = public_api::HttpMethod::kPost;
                }
            }
            else if (cfg.cu.api_action == "subgraphs" || cfg.cu.api_action == "subgraph" || cfg.cu.api_action == "node-replacements")
            {
                if (!cfg.cu.api_options.empty())
                    throw std::invalid_argument{ "ComfyUI catalog operations do not accept --comfyui-api-options" };
                boost::urls::url url{};
                url.set_path("/");
                if (cfg.cu.api_action == "subgraphs") url.segments().push_back("global_subgraphs");
                else if (cfg.cu.api_action == "node-replacements") url.segments().push_back("node_replacements");
                else
                {
                    url.segments().push_back("global_subgraphs");
                    url.segments().push_back(cfg.cu.api_subgraph_id);
                }
                target = url.encoded_path();
                method = public_api::HttpMethod::kGet;
            }
            else if (cfg.cu.api_action == "userdata-list" || cfg.cu.api_action == "userdata-list-v2")
            {
                boost::urls::url url{};
                const bool legacy{ cfg.cu.api_action == "userdata-list" };
                url.set_path(legacy ? "/userdata" : "/v2/userdata");
                const std::vector<std::string> allowed_fields{ "dir", "recurse", "full_info", "split", "path" };
                UrlParamsSetter params{ url };
                for (const auto& [key, value] : body.items())
                {
                    const bool is_path{ legacy ? key == "dir" : key == "path" };
                    if ((legacy ? key == "path" : key != "path")
                        || std::find(allowed_fields.begin(), allowed_fields.end(), key) == allowed_fields.end()
                        || (is_path ? !value.is_string() : (!value.is_string() && !value.is_boolean())))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfyui userdata listing requires string dir/path and string or boolean recurse/full_info/split fields" });
                    }
                    if (value.is_string()) params(key, value.get<std::string>());
                    else params(key, value.get<bool>());
                }
                if (legacy && (!body.contains("dir") || body.at("dir").get<std::string>().empty()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui userdata-list requires --comfyui-api-options dir" });
                }
                if (body.contains(legacy ? "dir" : "path")
                    && !IsSafeUserdataPath(body.at(legacy ? "dir" : "path").get<std::string>(), !legacy))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "ComfyUI userdata paths must be relative slash-separated paths without traversal" });
                }
                method = public_api::HttpMethod::kGet;
                target = url.encoded_target();
            }
            else if (cfg.cu.api_action == "userdata-get" || cfg.cu.api_action == "userdata-put"
                || cfg.cu.api_action == "userdata-delete" || cfg.cu.api_action == "userdata-move")
            {
                const bool move{ cfg.cu.api_action == "userdata-move" };
                if (!IsSafeUserdataPath(cfg.cu.userdata_path))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "ComfyUI userdata operations require a relative --comfyui-userdata-path without traversal" });
                }
                if (move && !IsSafeUserdataPath(cfg.cu.userdata_destination))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui userdata-move requires a safe relative --comfyui-userdata-destination" });
                }
                const bool query_supported{ cfg.cu.api_action == "userdata-put" || move };
                const std::vector<std::string> allowed_fields{ "full_info", "overwrite" };
                for (const auto& [key, value] : body.items())
                {
                    if (!query_supported || std::find(allowed_fields.begin(), allowed_fields.end(), key) == allowed_fields.end()
                        || (!value.is_string() && !value.is_boolean()))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "ComfyUI userdata file options accept only string/boolean full_info and overwrite fields on put/move" });
                    }
                }
                boost::urls::url url{};
                url.set_path("/");
                url.segments().push_back("userdata");
                url.segments().push_back(cfg.cu.userdata_path);
                if (move)
                {
                    url.segments().push_back("move");
                    url.segments().push_back(cfg.cu.userdata_destination);
                }
                UrlParamsSetter params{ url };
                for (const auto& [key, value] : body.items())
                {
                    if (value.is_string()) params(key, value.get<std::string>());
                    else params(key, value.get<bool>());
                }
                target = url.encoded_target();
                if (cfg.cu.api_action == "userdata-get") method = public_api::HttpMethod::kGet;
                else if (cfg.cu.api_action == "userdata-delete") method = public_api::HttpMethod::kDelete;
                else
                {
                    method = public_api::HttpMethod::kPost;
                    if (cfg.cu.api_action == "userdata-put")
                    {
                        if (cfg.cu.upload_file.empty() || !reader)
                        {
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "comfyui userdata-put requires --comfyui-upload-file" });
                        }
                        raw_body = filesystem::ReadBinaryFileToString(cfg.cu.upload_file, cfg, reader);
                    }
                }
            }
            else if (cfg.cu.api_action == "jobs")
            {
                static const std::vector<std::string> allowed_fields{ "status", "workflow_id", "sort_by", "sort_order", "limit", "offset" };
                boost::urls::url url{};
                url.set_path("/api/jobs");
                UrlParamsSetter params{ url };
                for (const auto& [key, value] : body.items())
                {
                    if (std::find(allowed_fields.begin(), allowed_fields.end(), key) == allowed_fields.end()
                        || ((key == "limit" || key == "offset") ? !value.is_number_integer() : !value.is_string()))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfyui jobs accepts status/workflow_id/sort_by/sort_order strings and integer limit/offset fields" });
                    }
                    if (value.is_string()) params(key, value.get<std::string>());
                    else params(key, value.get<std::int64_t>());
                }
                method = public_api::HttpMethod::kGet;
                target = url.encoded_target();
            }
            else if (cfg.cu.api_action == "job" || cfg.cu.api_action == "job-cancel")
            {
                if (cfg.cu.api_prompt_id.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui job operations require --comfyui-prompt-id" });
                }
                if (!body.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui job operations do not accept --comfyui-api-options" });
                }
                boost::urls::url url{};
                url.set_path("/");
                url.segments().push_back("api");
                url.segments().push_back("jobs");
                url.segments().push_back(cfg.cu.api_prompt_id);
                if (cfg.cu.api_action == "job-cancel")
                {
                    url.segments().push_back("cancel");
                    method = public_api::HttpMethod::kPost;
                }
                else method = public_api::HttpMethod::kGet;
                target = url.encoded_path();
            }
            else if (cfg.cu.api_action == "jobs-cancel")
            {
                if (!body.contains("job_ids") || body.size() != 1 || !body.at("job_ids").is_array()
                    || std::any_of(body.at("job_ids").begin(), body.at("job_ids").end(), [](const nlohmann::json& id)
                        { return !id.is_string() || id.get<std::string>().empty(); }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui jobs-cancel requires --comfyui-api-options job_ids as an array of non-empty IDs" });
                }
                target = "/api/jobs/cancel";
            }
            else if (cfg.cu.api_action == "view" || cfg.cu.api_action == "view-metadata")
            {
                const bool metadata{ cfg.cu.api_action == "view-metadata" };
                const std::vector<std::string> allowed_fields{ "filename", "type", "subfolder", "preview", "channel" };
                if (!body.contains("filename") || !body.at("filename").is_string()
                    || body.at("filename").get<std::string>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui view operations require --comfyui-api-options filename" });
                }
                if (metadata && body.size() != 1)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui view-metadata accepts only filename in --comfyui-api-options" });
                }
                boost::urls::url url{};
                url.set_path("/");
                if (metadata)
                {
                    if (cfg.cu.api_metadata_folder.empty() || cfg.cu.api_metadata_folder.find("..") != std::string::npos
                        || cfg.cu.api_metadata_folder.find('\\') != std::string::npos
                        || cfg.cu.api_metadata_folder.find('/') != std::string::npos)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfyui view-metadata folder must be a single safe path segment" });
                    }
                    url.segments().push_back("view_metadata");
                    url.segments().push_back(cfg.cu.api_metadata_folder);
                }
                else
                {
                    url.segments().push_back("view");
                    for (const auto& [key, value] : body.items())
                    {
                        if (std::find(allowed_fields.begin(), allowed_fields.end(), key) == allowed_fields.end()
                            || !value.is_string())
                        {
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "comfyui view options accept string filename/type/subfolder/preview/channel fields" });
                        }
                    }
                }
                UrlParamsSetter params{ url };
                for (const auto& [key, value] : body.items()) params(key, value.get<std::string>());
                method = public_api::HttpMethod::kGet;
                target = url.encoded_target();
            }
            else if (cfg.cu.api_action == "asset-hash-exists")
            {
                const std::string hash{ NormalizeAssetHash(cfg.cu.api_asset_hash) };
                boost::urls::url url{};
                url.set_path("/");
                url.segments().push_back("api");
                url.segments().push_back("assets");
                url.segments().push_back("hash");
                url.segments().push_back(hash);
                target = url.encoded_target();
                method = public_api::HttpMethod::kHead;
            }
            else if (cfg.cu.api_action == "asset-create-from-hash")
            {
                static const std::vector<std::string> allowed_fields{ "hash", "name", "tags", "user_metadata", "mime_type", "preview_id" };
                for (const auto& [key, value] : body.items())
                {
                    if (std::find(allowed_fields.begin(), allowed_fields.end(), key) == allowed_fields.end())
                        throw std::invalid_argument{ "Unsupported ComfyUI create-from-hash option: " + key };
                    if (key == "hash")
                    {
                        if (!value.is_string()) throw std::invalid_argument{ "ComfyUI create-from-hash hash must be a string" };
                        body[key] = NormalizeAssetHash(value.get<std::string>());
                    }
                    else if (key == "tags")
                    {
                        if (!value.is_array() || std::any_of(value.begin(), value.end(), [](const auto& tag)
                            { return !tag.is_string() || tag.template get_ref<const std::string&>().empty(); }))
                            throw std::invalid_argument{ "ComfyUI create-from-hash tags must be an array of non-empty strings" };
                        std::vector<std::string> tags;
                        nlohmann::json normalized_tags = nlohmann::json::array();
                        for (const auto& tag : value)
                        {
                            std::string normalized_tag{ tag.get<std::string>() };
                            const auto is_space = [](unsigned char character) { return std::isspace(character) != 0; };
                            normalized_tag.erase(normalized_tag.begin(), std::find_if_not(normalized_tag.begin(), normalized_tag.end(), is_space));
                            normalized_tag.erase(std::find_if_not(normalized_tag.rbegin(), normalized_tag.rend(), is_space).base(), normalized_tag.end());
                            if (!normalized_tag.empty() && std::find(tags.begin(), tags.end(), normalized_tag) == tags.end())
                            {
                                tags.push_back(std::move(normalized_tag));
                                normalized_tags.push_back(tags.back());
                            }
                        }
                        body[key] = std::move(normalized_tags);
                    }
                    else if (key == "user_metadata")
                    {
                        if (!value.is_object()) throw std::invalid_argument{ "ComfyUI create-from-hash user_metadata must be an object" };
                    }
                    else if ((key == "name" || key == "mime_type" || key == "preview_id") && !value.is_null() && !value.is_string())
                        throw std::invalid_argument{ "ComfyUI create-from-hash name, mime_type, and preview_id must be strings or null" };
                }
                if (!body.contains("hash")) throw std::invalid_argument{ "ComfyUI create-from-hash requires a BLAKE3 hash" };
                target = "/api/assets/from-hash";
                method = public_api::HttpMethod::kPost;
            }
            else if (cfg.cu.api_action == "asset-seed" || cfg.cu.api_action == "asset-seed-status"
                || cfg.cu.api_action == "asset-seed-cancel" || cfg.cu.api_action == "asset-prune")
            {
                boost::urls::url url{};
                url.set_path(cfg.cu.api_action == "asset-seed-status" ? "/api/assets/seed/status"
                    : cfg.cu.api_action == "asset-seed-cancel" ? "/api/assets/seed/cancel"
                    : cfg.cu.api_action == "asset-prune" ? "/api/assets/prune" : "/api/assets/seed");
                if (cfg.cu.api_action == "asset-seed")
                {
                    static const std::vector<std::string> allowed_roots{ "input", "models", "output" };
                    for (auto iterator = body.begin(); iterator != body.end();)
                    {
                        if (iterator.key() == "wait")
                        {
                            if (!iterator.value().is_boolean()) throw std::invalid_argument{ "ComfyUI asset seed wait must be a boolean" };
                            url.params().append({ { "wait", iterator.value().get<bool>() ? "true" : "false" } });
                            iterator = body.erase(iterator);
                        }
                        else
                        {
                            if (iterator.key() != "roots" || !iterator.value().is_array() || iterator.value().empty())
                                throw std::invalid_argument{ "ComfyUI asset seed accepts only a non-empty roots array and boolean wait" };
                            std::vector<std::string> roots;
                            for (const auto& root : iterator.value())
                            {
                                if (!root.is_string()) throw std::invalid_argument{ "ComfyUI asset seed roots must be strings" };
                                const std::string value{ root.get<std::string>() };
                                if (std::find(allowed_roots.begin(), allowed_roots.end(), value) == allowed_roots.end()
                                    || std::find(roots.begin(), roots.end(), value) != roots.end())
                                    throw std::invalid_argument{ "ComfyUI asset seed roots must be unique input, models, or output names" };
                                roots.push_back(value);
                            }
                            ++iterator;
                        }
                    }
                    method = public_api::HttpMethod::kPost;
                }
                else
                {
                    if (!body.empty()) throw std::invalid_argument{ "ComfyUI asset seed status, cancel, and prune accept no API options" };
                    method = cfg.cu.api_action == "asset-seed-status" ? public_api::HttpMethod::kGet : public_api::HttpMethod::kPost;
                }
                target = url.encoded_target();
            }
            else if (cfg.cu.api_action == "asset-export")
            {
                static const std::vector<std::string> allowed_fields{ "job_ids", "asset_ids", "naming_strategy", "job_asset_name_filters", "include_previews" };
                for (const auto& [key, value] : body.items())
                {
                    if (std::find(allowed_fields.begin(), allowed_fields.end(), key) == allowed_fields.end())
                        throw std::invalid_argument{ "Unsupported ComfyUI asset export option: " + key };
                    if ((key == "job_ids" || key == "asset_ids") && (!value.is_array()
                        || std::any_of(value.begin(), value.end(), [](const auto& item) { return !item.is_string(); })))
                        throw std::invalid_argument{ "ComfyUI asset export IDs must be arrays of strings" };
                    if (key == "asset_ids" && std::any_of(value.begin(), value.end(), [](const nlohmann::json& item)
                        { return !IsCanonicalComfyUuid(item.get_ref<const std::string&>()); }))
                        throw std::invalid_argument{ "ComfyUI asset export asset_ids must contain UUIDs" };
                    if (key == "naming_strategy" && (!value.is_string()
                        || (value != "group_by_job_id" && value != "preserve" && value != "asset_id" && value != "group_by_job_time")))
                        throw std::invalid_argument{ "ComfyUI asset export naming_strategy is invalid" };
                    if (key == "job_asset_name_filters")
                    {
                        if (!value.is_object()) throw std::invalid_argument{ "ComfyUI asset export filters must be an object" };
                        for (const auto& [job_id, names] : value.items())
                        {
                            if (job_id.empty() || !names.is_array() || names.empty()
                                || std::any_of(names.begin(), names.end(), [](const auto& name) { return !name.is_string(); }))
                                throw std::invalid_argument{ "ComfyUI asset export filter values must be non-empty arrays of strings" };
                        }
                    }
                    if (key == "include_previews" && !value.is_boolean())
                        throw std::invalid_argument{ "ComfyUI asset export include_previews must be a boolean" };
                }
                const auto has_ids = [&body](std::string_view key)
                {
                    return body.contains(key) && body.at(key).is_array() && !body.at(key).empty();
                };
                if (!has_ids("job_ids") && !has_ids("asset_ids"))
                    throw std::invalid_argument{ "ComfyUI asset export requires job_ids and/or asset_ids" };
                method = public_api::HttpMethod::kPost;
                target = "/api/assets/export";
            }
            else if (cfg.cu.api_action == "asset-export-status")
            {
                if (!body.empty()) throw std::invalid_argument{ "ComfyUI asset export status accepts no API options" };
                if (!IsCanonicalComfyUuid(cfg.cu.api_task_id)) throw std::invalid_argument{ "ComfyUI asset export task ID must be a UUID" };
                boost::urls::url url{};
                url.set_path("/");
                url.segments().push_back("api");
                url.segments().push_back("tasks");
                url.segments().push_back(cfg.cu.api_task_id);
                method = public_api::HttpMethod::kGet;
                target = url.encoded_target();
            }
            else if (cfg.cu.api_action == "asset-export-url" || cfg.cu.api_action == "asset-export-download")
            {
                if (!body.empty()) throw std::invalid_argument{ "ComfyUI asset export download actions accept no API options" };
                if (!IsSafeComfyExportName(cfg.cu.api_export_name)) throw std::invalid_argument{ "ComfyUI export name must be a .zip filename" };
                boost::urls::url url{};
                url.set_path("/");
                url.segments().push_back("api");
                if (cfg.cu.api_action == "asset-export-url")
                {
                    url.segments().push_back("assets");
                    url.segments().push_back("exports");
                    url.segments().push_back(cfg.cu.api_export_name);
                }
                else
                {
                    url.segments().push_back("view");
                    url.set_query("filename=" + cfg.cu.api_export_name + "&type=temp&subfolder=exports");
                }
                method = public_api::HttpMethod::kGet;
                target = url.encoded_target();
            }
            else if (cfg.cu.api_action == "asset-get" || cfg.cu.api_action == "asset-content"
                || cfg.cu.api_action == "asset-update" || cfg.cu.api_action == "asset-delete"
                || cfg.cu.api_action == "asset-tags-add" || cfg.cu.api_action == "asset-tags-remove")
            {
                const std::string& id{ cfg.cu.api_asset_id };
                if (id.size() != 36 || std::any_of(id.begin(), id.end(), [position = std::size_t{}](char value) mutable
                    { const bool separator{ position == 8 || position == 13 || position == 18 || position == 23 }; const bool valid{ separator ? value == '-' : (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f') || (value >= 'A' && value <= 'F') }; ++position; return !valid; }))
                    throw std::invalid_argument{ "ComfyUI asset ID must be a canonical UUID" };
                boost::urls::url url{};
                url.set_path("/");
                url.segments().push_back("api");
                url.segments().push_back("assets");
                url.segments().push_back(id);
                if (cfg.cu.api_action == "asset-tags-add" || cfg.cu.api_action == "asset-tags-remove")
                    url.segments().push_back("tags");
                if (cfg.cu.api_action == "asset-content")
                {
                    method = public_api::HttpMethod::kGet;
                    url.segments().push_back("content");
                    for (const auto& [key, value] : body.items())
                    {
                        static_cast<void>(value);
                        if (key != "disposition")
                            throw std::invalid_argument{ "ComfyUI asset content accepts only the disposition option" };
                    }
                    if (body.contains("disposition"))
                    {
                        if (!body.at("disposition").is_string())
                            throw std::invalid_argument{ "ComfyUI asset content disposition must be a string" };
                        std::string disposition{ body.at("disposition").get<std::string>() };
                        std::transform(disposition.begin(), disposition.end(), disposition.begin(), [](unsigned char value)
                            { return static_cast<char>(std::tolower(value)); });
                        const auto is_space = [](unsigned char value) { return std::isspace(value) != 0; };
                        disposition.erase(disposition.begin(), std::find_if_not(disposition.begin(), disposition.end(), is_space));
                        disposition.erase(std::find_if_not(disposition.rbegin(), disposition.rend(), is_space).base(), disposition.end());
                        if (disposition != "inline" && disposition != "attachment") disposition = "attachment";
                        url.params().append({ { "disposition", disposition } });
                    }
                }
                else if (cfg.cu.api_action == "asset-update")
                {
                    static const std::vector<std::string> allowed_fields{ "name", "user_metadata", "preview_id" };
                    bool has_update{};
                    for (const auto& [key, value] : body.items())
                    {
                        if (std::find(allowed_fields.begin(), allowed_fields.end(), key) == allowed_fields.end())
                            throw std::invalid_argument{ "Unsupported ComfyUI asset update option: " + key };
                        if (key == "user_metadata")
                        {
                            if (!value.is_null() && !value.is_object())
                                throw std::invalid_argument{ "ComfyUI asset update user_metadata must be an object or null" };
                        }
                        else if (!value.is_null() && !value.is_string())
                            throw std::invalid_argument{ "ComfyUI asset update name and preview_id must be strings or null" };
                        if (!value.is_null()) has_update = true;
                    }
                    if (!has_update) throw std::invalid_argument{ "ComfyUI asset update requires a non-null name, user_metadata, or preview_id" };
                    if (body.contains("preview_id") && body.at("preview_id").is_string())
                    {
                        std::string preview_id{ body.at("preview_id").get<std::string>() };
                        std::transform(preview_id.begin(), preview_id.end(), preview_id.begin(), [](unsigned char character)
                            { return static_cast<char>(std::tolower(character)); });
                        std::string asset_id{ id };
                        std::transform(asset_id.begin(), asset_id.end(), asset_id.begin(), [](unsigned char character)
                            { return static_cast<char>(std::tolower(character)); });
                        if (preview_id == asset_id) throw std::invalid_argument{ "ComfyUI asset cannot reference itself as preview_id" };
                    }
                    method = public_api::HttpMethod::kPut;
                }
                else if (cfg.cu.api_action == "asset-tags-add" || cfg.cu.api_action == "asset-tags-remove")
                {
                    if (body.size() != 1 || !body.contains("tags"))
                        throw std::invalid_argument{ "ComfyUI asset tag mutation accepts only a tags array" };
                    body["tags"] = NormalizeAssetMutationTags(body.at("tags"));
                    method = cfg.cu.api_action == "asset-tags-add" ? public_api::HttpMethod::kPost : public_api::HttpMethod::kDelete;
                }
                else if (cfg.cu.api_action == "asset-delete")
                {
                    if (!body.empty()) throw std::invalid_argument{ "ComfyUI asset delete does not accept API options" };
                    method = public_api::HttpMethod::kDelete;
                }
                else method = public_api::HttpMethod::kGet;
                target = url.encoded_target();
            }
            else if (cfg.cu.api_action == "asset-list")
            {
                static const std::vector<std::string> list_fields{
                    "include_tags", "exclude_tags", "tags_all", "tags_any", "tags_none", "name_contains",
                    "limit", "offset", "after", "sort", "order" };
                boost::urls::url url{};
                url.set_path("/api/assets");
                for (const auto& [key, value] : body.items())
                {
                    if (std::find(list_fields.begin(), list_fields.end(), key) == list_fields.end())
                        throw std::invalid_argument{ "Unsupported ComfyUI asset list option: " + key };
                    if (key == "include_tags" || key == "exclude_tags" || key == "tags_all" || key == "tags_any" || key == "tags_none")
                    {
                        if (!value.is_array() || std::any_of(value.begin(), value.end(), [](const auto& tag)
                            { return !tag.is_string() || tag.template get_ref<const std::string&>().empty(); }))
                            throw std::invalid_argument{ "ComfyUI asset list tag filters must be arrays of non-empty strings" };
                        for (const auto& tag : value) url.params().append({ { key, tag.template get_ref<const std::string&>() } });
                    }
                    else if (key == "limit" || key == "offset")
                    {
                        if (!value.is_number_integer() || (key == "limit" && (value < 1 || value > 500))
                            || (key == "offset" && value < 0))
                            throw std::invalid_argument{ "ComfyUI asset list limit must be 1-500 and offset must be non-negative" };
                        const std::string number{ value.dump() };
                        url.params().append({ { key, number } });
                    }
                    else
                    {
                        if (!value.is_string()) throw std::invalid_argument{ "ComfyUI asset list string filters must be strings" };
                        const std::string& text{ value.get_ref<const std::string&>() };
                        if ((key == "sort" && text != "name" && text != "created_at" && text != "updated_at"
                                && text != "size" && text != "last_access_time")
                            || (key == "order" && text != "asc" && text != "desc"))
                            throw std::invalid_argument{ "ComfyUI asset list sort or order is not supported" };
                        url.params().append({ { key, text } });
                    }
                }
                const auto has_filter = [&](std::string_view key)
                {
                    return body.contains(key) && body.at(key).is_array() && !body.at(key).empty();
                };
                if ((has_filter("include_tags") && has_filter("tags_all"))
                    || (has_filter("exclude_tags") && has_filter("tags_none")))
                    throw std::invalid_argument{ "ComfyUI asset list cannot combine deprecated and replacement tag filters" };
                if (body.contains("after") && body.at("after").is_string() && !body.at("after").get_ref<const std::string&>().empty()
                    && body.contains("sort") && body.at("sort") == "last_access_time")
                    throw std::invalid_argument{ "ComfyUI asset cursor pagination does not support sort=last_access_time" };
                target = url.encoded_target();
                method = public_api::HttpMethod::kGet;
            }
            else if (cfg.cu.api_action == "asset-tags")
            {
                static const std::vector<std::string> allowed_fields{ "prefix", "limit", "offset", "order", "include_zero" };
                boost::urls::url url{};
                url.set_path("/api/tags");
                for (const auto& [key, value] : body.items())
                {
                    if (std::find(allowed_fields.begin(), allowed_fields.end(), key) == allowed_fields.end())
                        throw std::invalid_argument{ "Unsupported ComfyUI asset tags option: " + key };
                    if (key == "prefix")
                    {
                        if (!value.is_string()) throw std::invalid_argument{ "ComfyUI asset tags prefix must be a string" };
                        std::string prefix{ value.get<std::string>() };
                        const auto is_space = [](unsigned char character) { return std::isspace(character) != 0; };
                        prefix.erase(prefix.begin(), std::find_if_not(prefix.begin(), prefix.end(), is_space));
                        prefix.erase(std::find_if_not(prefix.rbegin(), prefix.rend(), is_space).base(), prefix.end());
                        if (!prefix.empty()) url.params().append({ { key, prefix } });
                    }
                    else if (key == "limit" || key == "offset")
                    {
                        if (!value.is_number_integer() || (key == "limit" && (value < 1 || value > 1000))
                            || (key == "offset" && (value < 0 || value > 10000000)))
                            throw std::invalid_argument{ "ComfyUI asset tags limit or offset is out of range" };
                        const std::string number{ value.dump() };
                        url.params().append({ { key, number } });
                    }
                    else if (key == "order")
                    {
                        if (!value.is_string() || (value != "count_desc" && value != "name_asc"))
                            throw std::invalid_argument{ "ComfyUI asset tags order must be count_desc or name_asc" };
                        url.params().append({ { key, value.get_ref<const std::string&>() } });
                    }
                    else
                    {
                        if (!value.is_boolean()) throw std::invalid_argument{ "ComfyUI asset tags include_zero must be a boolean" };
                        url.params().append({ { key, value.get<bool>() ? "true" : "false" } });
                    }
                }
                target = url.encoded_target();
                method = public_api::HttpMethod::kGet;
            }
            else if (cfg.cu.api_action == "asset-tags-refine")
            {
                static const std::vector<std::string> allowed_fields{
                    "include_tags", "exclude_tags", "tags_all", "tags_any", "tags_none", "name_contains", "limit" };
                boost::urls::url url{};
                url.set_path("/api/assets/tags/refine");
                const auto append_tag_values = [&url](const std::string& key, const nlohmann::json& value)
                {
                    const auto append_csv = [&url, &key](std::string_view csv)
                    {
                        std::size_t start{};
                        while (start <= csv.size())
                        {
                            const std::size_t comma{ csv.find(',', start) };
                            std::string tag{ csv.substr(start, comma == std::string_view::npos ? csv.size() - start : comma - start) };
                            const auto is_space = [](unsigned char character) { return std::isspace(character) != 0; };
                            tag.erase(tag.begin(), std::find_if_not(tag.begin(), tag.end(), is_space));
                            tag.erase(std::find_if_not(tag.rbegin(), tag.rend(), is_space).base(), tag.end());
                            if (!tag.empty()) url.params().append({ { key, tag } });
                            if (comma == std::string_view::npos) break;
                            start = comma + 1;
                        }
                    };
                    if (value.is_string()) append_csv(value.get_ref<const std::string&>());
                    else if (value.is_array())
                    {
                        for (const auto& tag : value)
                        {
                            if (!tag.is_string())
                                throw std::invalid_argument{ "ComfyUI asset tag filters must contain strings" };
                            append_csv(tag.get_ref<const std::string&>());
                        }
                    }
                    else throw std::invalid_argument{ "ComfyUI asset tag filters must be strings or arrays of strings" };
                };
                for (const auto& [key, value] : body.items())
                {
                    if (std::find(allowed_fields.begin(), allowed_fields.end(), key) == allowed_fields.end())
                        throw std::invalid_argument{ "Unsupported ComfyUI asset tag refinement option: " + key };
                    if (key == "include_tags" || key == "exclude_tags" || key == "tags_all" || key == "tags_any" || key == "tags_none")
                        append_tag_values(key, value);
                    else if (key == "limit")
                    {
                        if (!value.is_number_integer() || value < 1 || value > 1000)
                            throw std::invalid_argument{ "ComfyUI asset tag refinement limit must be 1-1000" };
                        url.params().append({ { key, value.dump() } });
                    }
                    else
                    {
                        if (!value.is_string())
                            throw std::invalid_argument{ "ComfyUI asset tag refinement name_contains must be a string" };
                        url.params().append({ { key, value.get_ref<const std::string&>() } });
                    }
                }
                const auto has_filter = [&](std::string_view key)
                {
                    return body.contains(key) && !body.at(key).empty();
                };
                if ((has_filter("include_tags") && has_filter("tags_all"))
                    || (has_filter("exclude_tags") && has_filter("tags_none")))
                    throw std::invalid_argument{ "ComfyUI asset tag refinement cannot combine deprecated and replacement tag filters" };
                target = url.encoded_target();
                method = public_api::HttpMethod::kGet;
            }
            else if (cfg.cu.api_action == "asset-upload")
            {
                const std::filesystem::path file_path{ cfg.cu.upload_file };
                const std::string file_data{ cfg.cu.upload_file.empty() ? "" : reader(file_path, std::ios::binary) };
                const std::string boundary{ GenerateBoundary() };
                raw_body = MakeAssetBody(file_data, cfg.cu.upload_file.empty() ? "" : file_path.filename().string(), boundary, body);
                multipart_content_type = MakeImageContentType(boundary);
                target = "/api/assets";
                method = public_api::HttpMethod::kPost;
            }
            else if (cfg.cu.api_action == "upload-image" || cfg.cu.api_action == "upload-mask")
            {
                if (cfg.cu.upload_file.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "ComfyUI upload requires --comfyui-upload-file" });
                }
                const bool mask{ cfg.cu.api_action == "upload-mask" };
                if (mask)
                {
                    if (!body.contains("original_ref") || !body.at("original_ref").is_object()
                        || !body.at("original_ref").contains("filename")
                        || !body.at("original_ref").at("filename").is_string()
                        || body.at("original_ref").at("filename").get<std::string>().empty())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfyui upload-mask requires --comfyui-api-options original_ref.filename" });
                    }
                    const std::string original_filename{ body.at("original_ref").at("filename").get<std::string>() };
                    if (original_filename.find("..") != std::string::npos
                        || original_filename.find('/') != std::string::npos
                        || original_filename.find('\\') != std::string::npos)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfyui upload-mask original_ref.filename must be a filename without path traversal" });
                    }
                    if (body.contains("original_ref") && body.at("original_ref").contains("subfolder")
                        && (!body.at("original_ref").at("subfolder").is_string()
                            || body.at("original_ref").at("subfolder").get<std::string>().find("..") != std::string::npos
                            || body.at("original_ref").at("subfolder").get<std::string>().find('\\') != std::string::npos
                            || (!body.at("original_ref").at("subfolder").get<std::string>().empty()
                                && body.at("original_ref").at("subfolder").get<std::string>().front() == '/')))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfyui upload-mask original_ref.subfolder must not contain path traversal" });
                    }
                }
                else if (body.contains("original_ref"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui upload-image does not accept original_ref" });
                }
                if (!mask && !body.contains("overwrite")) body["overwrite"] = true;
                target = mask ? "/upload/mask" : cfg.cu.upload_image_target;
                return UploadFile(cfg, cfg.cu.upload_file, target, body, executor, reader);
            }
            else if (cfg.cu.api_action == "queue")
            {
                if (!cfg.cu.api_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui queue does not accept --comfyui-api-options" });
                }
                method = public_api::HttpMethod::kGet;
                target = "/queue";
            }
            else if (cfg.cu.api_action == "object-info")
            {
                if (!cfg.cu.api_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui object-info does not accept --comfyui-api-options" });
                }
                boost::urls::url url{};
                url.set_path("/");
                url.segments().push_back("object_info");
                if (!cfg.cu.api_node_class.empty()) url.segments().push_back(cfg.cu.api_node_class);
                method = public_api::HttpMethod::kGet;
                target = url.encoded_path();
            }
            else if (cfg.cu.api_action == "models-experimental" || cfg.cu.api_action == "models-experimental-folder"
                || cfg.cu.api_action == "model-preview")
            {
                if (!cfg.cu.api_options.empty()) throw std::invalid_argument{ "ComfyUI experimental model operations do not accept --comfyui-api-options" };
                boost::urls::url url{};
                url.set_path("/experiment/models");
                if (cfg.cu.api_action == "models-experimental") target = url.encoded_path();
                else
                {
                    if (cfg.cu.api_model_folder.empty()) throw std::invalid_argument{ "ComfyUI experimental model operation requires --comfyui-model-folder" };
                    const std::string_view folder{ cfg.cu.api_model_folder };
                    if (folder == "." || folder == ".." || folder.find('/') != std::string_view::npos
                        || folder.find('\\') != std::string_view::npos
                        || std::any_of(folder.begin(), folder.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
                        throw std::invalid_argument{ "ComfyUI experimental model folder must be a single safe path segment" };
                    if (cfg.cu.api_action == "models-experimental-folder") url.segments().push_back(cfg.cu.api_model_folder);
                    else
                    {
                        if (cfg.cu.api_model_file.empty() || cfg.cu.api_model_path_index.empty()
                            || !std::all_of(cfg.cu.api_model_path_index.begin(), cfg.cu.api_model_path_index.end(), [](unsigned char c) { return std::isdigit(c); }))
                            throw std::invalid_argument{ "ComfyUI model-preview requires a non-negative --comfyui-model-path-index and --comfyui-model-file" };
                        const std::string_view file{ cfg.cu.api_model_file };
                        if (file.front() == '/' || file.back() == '/' || file.find('\\') != std::string_view::npos
                            || std::any_of(file.begin(), file.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
                            throw std::invalid_argument{ "ComfyUI model preview path must be relative and slash-separated" };
                        url.set_path("/experiment/models/preview");
                        url.segments().push_back(cfg.cu.api_model_folder);
                        url.segments().push_back(cfg.cu.api_model_path_index);
                        std::size_t start{};
                        while (start < file.size())
                        {
                            const std::size_t end{ file.find('/', start) };
                            const std::string_view segment{ file.substr(start, end == std::string_view::npos ? file.size() - start : end - start) };
                            if (segment.empty() || segment == "." || segment == "..") throw std::invalid_argument{ "ComfyUI model preview path contains an unsafe segment" };
                            url.segments().push_back(segment);
                            if (end == std::string_view::npos) break;
                            start = end + 1;
                        }
                    }
                    target = url.encoded_path();
                }
                method = public_api::HttpMethod::kGet;
            }
            else if (cfg.cu.api_action == "models" || cfg.cu.api_action == "models-folder"
                || cfg.cu.api_action == "embeddings" || cfg.cu.api_action == "extensions" || cfg.cu.api_action == "features")
            {
                if (!cfg.cu.api_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "ComfyUI listing actions do not accept --comfyui-api-options" });
                }
                boost::urls::url url{};
                url.set_path("/");
                if (cfg.cu.api_action == "models")
                {
                    if (!cfg.cu.api_model_folder.empty())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfyui models does not accept --comfyui-model-folder; use models-folder" });
                    }
                    url.segments().push_back("models");
                }
                else if (cfg.cu.api_action == "models-folder")
                {
                    if (cfg.cu.api_model_folder.empty())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfyui models-folder requires --comfyui-model-folder" });
                    }
                    url.segments().push_back("models");
                    url.segments().push_back(cfg.cu.api_model_folder);
                }
                else if (cfg.cu.api_action == "embeddings") url.segments().push_back("embeddings");
                else if (cfg.cu.api_action == "extensions") url.segments().push_back("extensions");
                else url.segments().push_back("features");
                method = public_api::HttpMethod::kGet;
                target = url.encoded_path();
            }
            else if (cfg.cu.api_action == "history")
            {
                for (const auto& [key, value] : body.items())
                {
                    if ((key != "max_items" && key != "offset") || !value.is_number_integer())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfyui history options accept only integer max_items and offset fields" });
                    }
                }
                boost::urls::url url{};
                url.set_path("/history");
                UrlParamsSetter params{ url };
                if (body.contains("max_items")) params("max_items", body.at("max_items").get<std::int64_t>());
                if (body.contains("offset")) params("offset", body.at("offset").get<std::int64_t>());
                method = public_api::HttpMethod::kGet;
                target = url.encoded_target();
            }
            else if (cfg.cu.api_action == "history-item")
            {
                if (cfg.cu.api_prompt_id.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui history-item requires --comfyui-prompt-id" });
                }
                if (!cfg.cu.api_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui history-item does not accept --comfyui-api-options" });
                }
                boost::urls::url url{};
                url.set_path("/");
                url.segments().push_back("history");
                url.segments().push_back(cfg.cu.api_prompt_id);
                method = public_api::HttpMethod::kGet;
                target = url.encoded_path();
            }
            else if (cfg.cu.api_action == "history-update")
            {
                if (body.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui history-update requires --comfyui-api-options" });
                }
                if (body.contains("clear") && !body.at("clear").is_boolean())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui history-update clear must be a boolean" });
                }
                if (body.contains("delete"))
                {
                    const nlohmann::json& ids{ body.at("delete") };
                    if (!ids.is_array() || std::any_of(ids.begin(), ids.end(), [](const nlohmann::json& id)
                        { return !id.is_string() || id.get<std::string>().empty(); }))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfyui history-update delete must be an array of non-empty prompt IDs" });
                    }
                }
                if (!body.contains("clear") && !body.contains("delete"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui history-update requires clear or delete" });
                }
                target = "/history";
            }
            else if (cfg.cu.api_action == "queue-update")
            {
                target = "/queue";
                if (body.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui queue-update requires --comfyui-api-options" });
                }
            }
            else if (cfg.cu.api_action == "interrupt") target = "/interrupt";
            else if (cfg.cu.api_action == "free") target = "/free";
            else
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "unsupported ComfyUI API action: " + cfg.cu.api_action });
            }

            const bool is_internal_route{ generic_request && (target == "/internal" || target.starts_with("/internal/")) };
            if (cfg.cu.api_prefix == "api" && !is_internal_route && target != "/api" && !target.starts_with("/api/"))
            {
                target.insert(0, "/api");
            }
            else if (!cfg.cu.api_prefix.empty() && cfg.cu.api_prefix != "legacy" && cfg.cu.api_prefix != "api")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "comfyui-api-prefix must be legacy or api" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.cu.host, cfg.cu.port, target,
                generic_request ? std::move(raw_body)
                    : method == public_api::HttpMethod::kGet || method == public_api::HttpMethod::kHead
                    || (method == public_api::HttpMethod::kDelete && cfg.cu.api_action != "asset-tags-remove")
                    || cfg.cu.api_action == "userdata-move" || (cfg.cu.api_action == "asset-seed" && body.empty())
                    || cfg.cu.api_action == "asset-seed-cancel" || cfg.cu.api_action == "asset-prune" ? ""
                    : cfg.cu.api_action == "userdata-put" || cfg.cu.api_action == "asset-upload" ? std::move(raw_body) : body.dump(), std::move(options)) };
            request.method = method;
            if (generic_request) request.content_type = cfg.cu.api_content_type;
            if (generic_request || cfg.cu.api_action.starts_with("asset-export")) AddComfyApiHeaders(cfg, request);
            if (!cfg.cu.api_user_id.empty())
            {
                if (!IsSafeComfyUserId(cfg.cu.api_user_id))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "--comfyui-user-id must contain only letters, digits, hyphens, and underscores" });
                }
                request.headers.emplace("comfy-user", cfg.cu.api_user_id);
            }
            if (cfg.cu.api_action == "userdata-put") request.content_type = "application/octet-stream";
            if (settings_set) request.content_type = "application/json";
            if (cfg.cu.api_action == "asset-upload") request.content_type = multipart_content_type;
            const public_api::HttpResponseData response{ executor(request) };
            if (cfg.cu.api_action == "asset-hash-exists")
            {
                if (response.status_code == 404)
                {
                    if (!response.body.empty())
                        throw std::runtime_error{ "ComfyUI asset hash check returned a body for HTTP 404" };
                    return R"({"exists":false})";
                }
                public_api::EnsureSuccess(response);
                if (response.status_code != 200 || !response.body.empty())
                    throw std::runtime_error{ "ComfyUI asset hash check must return an empty HTTP 200 or 404 response" };
                return R"({"exists":true})";
            }
            public_api::EnsureSuccess(response);
            if (cfg.cu.api_action == "model-preview")
            {
                if (response.status_code != 200 || response.content_type != "image/webp" || response.body.size() < 12
                    || response.body.compare(0, 4, "RIFF") != 0 || response.body.compare(8, 4, "WEBP") != 0)
                    throw std::runtime_error{ "ComfyUI model preview must return a WebP image" };
                return response.body;
            }
            if (cfg.cu.api_action == "models-experimental" || cfg.cu.api_action == "models-experimental-folder")
            {
                if (response.status_code != 200) throw std::runtime_error{ "ComfyUI experimental model listing must return HTTP 200" };
                const nlohmann::json result = nlohmann::json::parse(response.body);
                if (!result.is_array()) throw std::runtime_error{ "ComfyUI experimental model listing must return an array" };
                for (const auto& entry : result)
                {
                    if (!entry.is_object() || !entry.contains("name") || !entry.at("name").is_string())
                        throw std::runtime_error{ "ComfyUI experimental model listing contains an invalid entry" };
                    if (cfg.cu.api_action == "models-experimental")
                    {
                        if (!entry.contains("folders") || !entry.at("folders").is_array() || !entry.contains("extensions") || !entry.at("extensions").is_array())
                            throw std::runtime_error{ "ComfyUI experimental model folder catalog contains an invalid entry" };
                        for (const auto& value : entry.at("folders")) if (!value.is_string()) throw std::runtime_error{ "Invalid ComfyUI model folder name" };
                        for (const auto& value : entry.at("extensions")) if (!value.is_string()) throw std::runtime_error{ "Invalid ComfyUI model extension" };
                    }
                    else if (!entry.contains("pathIndex") || !entry.at("pathIndex").is_number_integer()
                        || !entry.contains("modified") || !entry.at("modified").is_number()
                        || !entry.contains("created") || !entry.at("created").is_number()
                        || !entry.contains("size") || !entry.at("size").is_number())
                        throw std::runtime_error{ "ComfyUI experimental model file entry is invalid" };
                }
            }
            if (cfg.cu.api_action == "settings-get")
            {
                if (response.status_code != 200) throw std::runtime_error{ "ComfyUI settings GET must return HTTP 200" };
                const nlohmann::json value = nlohmann::json::parse(response.body);
                if (cfg.cu.api_setting_id.empty() && !value.is_object())
                    throw std::runtime_error{ "ComfyUI settings GET must return a JSON object" };
            }
            if (settings_set && (response.status_code != 200 || !response.body.empty()))
                throw std::runtime_error{ "ComfyUI settings POST must return an empty HTTP 200 response" };
            if (cfg.cu.api_action == "subgraphs" || cfg.cu.api_action == "node-replacements")
            {
                if (response.status_code != 200) throw std::runtime_error{ "ComfyUI catalog GET must return HTTP 200" };
                const nlohmann::json result = nlohmann::json::parse(response.body);
                if (!result.is_object()) throw std::runtime_error{ "ComfyUI catalog GET must return a JSON object" };
                if (cfg.cu.api_action == "subgraphs")
                {
                    for (const auto& [subgraph_id, entry] : result.items())
                    {
                        if (subgraph_id.empty() || !entry.is_object() || !entry.contains("source") || !entry.at("source").is_string()
                            || !entry.contains("name") || !entry.at("name").is_string()
                            || !entry.contains("info") || !entry.at("info").is_object() || entry.contains("path") || entry.contains("data"))
                            throw std::runtime_error{ "ComfyUI global subgraph list contains an invalid entry" };
                    }
                }
                else
                {
                    for (const auto& [old_node_id, replacements] : result.items())
                    {
                        if (old_node_id.empty() || !replacements.is_array())
                            throw std::runtime_error{ "ComfyUI node replacement list contains an invalid entry" };
                        for (const nlohmann::json& replacement : replacements)
                        {
                            if (!replacement.is_object() || !replacement.contains("new_node_id")
                                || !replacement.at("new_node_id").is_string() || replacement.at("new_node_id").get<std::string>().empty())
                                throw std::runtime_error{ "ComfyUI node replacement contains an invalid mapping" };
                        }
                    }
                }
            }
            if (cfg.cu.api_action == "subgraph")
            {
                if (response.status_code != 200) throw std::runtime_error{ "ComfyUI subgraph GET must return HTTP 200" };
                const nlohmann::json result = nlohmann::json::parse(response.body);
                if (!result.is_null() && (!result.is_object() || !result.contains("source") || !result.at("source").is_string()
                    || !result.contains("name") || !result.at("name").is_string() || !result.contains("info")
                    || !result.at("info").is_object() || !result.contains("data") || !result.at("data").is_string()
                    || result.contains("path")))
                    throw std::runtime_error{ "ComfyUI global subgraph detail response is invalid" };
            }
            if (cfg.cu.api_action == "asset-content" && response.status_code != 200)
                throw std::runtime_error{ "ComfyUI asset content returned an invalid success status" };
            if (cfg.cu.api_action == "asset-delete" && (response.status_code != 204 || !response.body.empty()))
                throw std::runtime_error{ "ComfyUI asset delete must return an empty HTTP 204 response" };
            if (cfg.cu.api_action == "asset-seed") ValidateAssetSeedResponse(response);
            if (cfg.cu.api_action == "asset-seed-status") ValidateAssetSeedStatusResponse(response);
            if (cfg.cu.api_action == "asset-seed-cancel") ValidateAssetSeedCancelResponse(response);
            if (cfg.cu.api_action == "asset-prune") ValidateAssetPruneResponse(response);
            if (cfg.cu.api_action == "asset-export") ValidateAssetExportCreateResponse(response);
            if (cfg.cu.api_action == "asset-export-status") ValidateAssetExportTaskResponse(response, cfg.cu.api_task_id);
            if (cfg.cu.api_action == "asset-export-url") ValidateAssetExportUrlResponse(response, cfg.cu.api_export_name);
            if (cfg.cu.api_action == "asset-export-download" && response.status_code != 200)
                throw std::runtime_error{ "ComfyUI asset export download must return HTTP 200" };
            if (cfg.cu.api_action == "asset-tags-add") ValidateAssetTagMutationResponse(response, false);
            if (cfg.cu.api_action == "asset-tags-remove") ValidateAssetTagMutationResponse(response, true);
            if (cfg.cu.api_action == "asset-upload") ValidateAssetCreatedResponse(response);
            if (cfg.cu.api_action == "asset-create-from-hash") ValidateAssetCreatedResponse(response, false);
            if (cfg.cu.api_action == "asset-list") ValidateAssetListResponse(response);
            if (cfg.cu.api_action == "asset-tags") ValidateAssetTagsResponse(response);
            if (cfg.cu.api_action == "asset-tags-refine") ValidateAssetTagHistogramResponse(response);
            if (cfg.cu.api_action == "asset-get" || cfg.cu.api_action == "asset-update") ValidateAssetResponse(response);
            return response.body;
        }

        bool ApiReturnsBinary(const CuParameters& parameters)
        {
            return parameters.api_action == "view" || parameters.api_action == "userdata-get" || parameters.api_action == "asset-content" || parameters.api_action == "model-preview"
                || parameters.api_action == "asset-export-download"
                || (parameters.api_action == "request" && parameters.api_raw_response);
        }
    } // namespace cu
} // namespace hermit
