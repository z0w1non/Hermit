#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"

#include "cu_asset_api_internal.hpp"

namespace hermit
{
    namespace cu
    {
        namespace detail
        {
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
            void ValidateAssetCreatedResponse(const public_api::HttpResponseData& response, bool validate_created_status)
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
    } // namespace cu
} // namespace hermit
