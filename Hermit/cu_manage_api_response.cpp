#include <algorithm>
#include <stdexcept>
#include <string>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "cu_asset_api_internal.hpp"
#include "cu_manage_api_internal.hpp"
#include "json_object_keys_internal.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    namespace cu
    {
        namespace detail
        {
            std::string ValidateManageApiResponse(const Config& cfg, const public_api::HttpResponseData& response)
            {
                const bool settings_set{ cfg.cu.api_action == "settings-set" };
                const auto& action{ cfg.cu.api_action };
                if (action == "deploy-summary" || action == "deploy-bundle")
                {
                    public_api::EnsureSuccess(response);
                    if (response.status_code != 200) throw std::invalid_argument{ "deploy status" };
                    const auto result = hermit::internal::ParseJsonWithUniqueKeys(response.body);
                    if (!result.is_object()) throw std::invalid_argument{ "deploy response" };
                    if (action == "deploy-summary")
                    {
                        for (const char* field : { "custom_nodes", "models" })
                            if (!result.contains(field) || !result.at(field).is_number_integer()
                                || result.at(field).get<double>() < 0) throw std::invalid_argument{ "deploy summary" };
                    }
                    else
                    {
                        for (const char* field : { "url", "bundle_id", "workspace_id", "expires_at" })
                            if (!result.contains(field) || !result.at(field).is_string()
                                || result.at(field).get_ref<const std::string&>().empty())
                                throw std::invalid_argument{ "deploy bundle response" };
                    }
                    return response.body;
                }
                if (action == "chat-files" || action == "chat-history" || action == "chat-waiting"
                    || action == "chat-create" || action == "chat-input" || action == "chat-reset")
                {
                    public_api::EnsureSuccess(response);
                    if (response.status_code != (action == "chat-create" ? 201 : 200))
                        throw std::invalid_argument{ "ComfyUI chat returned an unexpected status" };
                    const auto result = hermit::internal::ParseJsonWithUniqueKeys(response.body);
                    const auto string_field = [](const nlohmann::json& value, const char* key)
                    {
                        return value.is_object() && value.contains(key) && value.at(key).is_string();
                    };
                    bool valid{};
                    if (action == "chat-files")
                        valid = result.is_array() && std::all_of(result.begin(), result.end(),
                            [](const auto& item) { return item.is_string(); });
                    else if (action == "chat-history" || action == "chat-waiting")
                        valid = result.is_array() && std::all_of(result.begin(), result.end(), [&](const auto& item)
                        {
                            if (action == "chat-waiting")
                                return string_field(item, "prompt_id") && string_field(item, "request_id")
                                    && string_field(item, "node_id");
                            return string_field(item, "kind") && (item.at("kind") == "user" || item.at("kind") == "assistant")
                                && string_field(item, "text") && string_field(item, "message_id");
                        });
                    else
                    {
                        const char* key{ action == "chat-input" ? "request_id" : "filename" };
                        const auto body = hermit::internal::ParseJsonWithUniqueKeys(cfg.cu.api_options);
                        valid = string_field(result, key) && result.at(key) == body.at(key);
                    }
                    if (!valid) throw std::invalid_argument{ "ComfyUI chat returned an invalid response" };
                    return response.body;
                }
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
                const nlohmann::json result = hermit::internal::ParseJsonWithUniqueKeys(response.body);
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
                const nlohmann::json value = hermit::internal::ParseJsonWithUniqueKeys(response.body);
                if (cfg.cu.api_setting_id.empty() && !value.is_object())
                    throw std::runtime_error{ "ComfyUI settings GET must return a JSON object" };
            }
            if (settings_set && (response.status_code != 200 || !response.body.empty()))
                throw std::runtime_error{ "ComfyUI settings POST must return an empty HTTP 200 response" };
            if (cfg.cu.api_action == "subgraphs" || cfg.cu.api_action == "node-replacements")
            {
                if (response.status_code != 200) throw std::runtime_error{ "ComfyUI catalog GET must return HTTP 200" };
                const nlohmann::json result = hermit::internal::ParseJsonWithUniqueKeys(response.body);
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
                                || !replacement.at("new_node_id").is_string() || replacement.at("new_node_id").get_ref<const std::string&>().empty())
                                throw std::runtime_error{ "ComfyUI node replacement contains an invalid mapping" };
                        }
                    }
                }
            }
            if (cfg.cu.api_action == "subgraph")
            {
                if (response.status_code != 200) throw std::runtime_error{ "ComfyUI subgraph GET must return HTTP 200" };
                const nlohmann::json result = hermit::internal::ParseJsonWithUniqueKeys(response.body);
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
            if (cfg.cu.api_action == "asset-seed") detail::ValidateAssetSeedResponse(response);
            if (cfg.cu.api_action == "asset-seed-status") detail::ValidateAssetSeedStatusResponse(response);
            if (cfg.cu.api_action == "asset-seed-cancel") detail::ValidateAssetSeedCancelResponse(response);
            if (cfg.cu.api_action == "asset-prune") detail::ValidateAssetPruneResponse(response);
            if (cfg.cu.api_action == "asset-export") detail::ValidateAssetExportCreateResponse(response);
            if (cfg.cu.api_action == "asset-export-status") detail::ValidateAssetExportTaskResponse(response, cfg.cu.api_task_id);
            if (cfg.cu.api_action == "asset-export-url") detail::ValidateAssetExportUrlResponse(response, cfg.cu.api_export_name);
            if (cfg.cu.api_action == "asset-export-download" && response.status_code != 200)
                throw std::runtime_error{ "ComfyUI asset export download must return HTTP 200" };
            if (cfg.cu.api_action == "asset-tags-add") detail::ValidateAssetTagMutationResponse(response, false);
            if (cfg.cu.api_action == "asset-tags-remove") detail::ValidateAssetTagMutationResponse(response, true);
            if (cfg.cu.api_action == "asset-upload") detail::ValidateAssetCreatedResponse(response);
            if (cfg.cu.api_action == "asset-create-from-hash") detail::ValidateAssetCreatedResponse(response, false);
            if (cfg.cu.api_action == "asset-list") detail::ValidateAssetListResponse(response);
            if (cfg.cu.api_action == "asset-tags") detail::ValidateAssetTagsResponse(response);
            if (cfg.cu.api_action == "asset-tags-refine") detail::ValidateAssetTagHistogramResponse(response);
            if (cfg.cu.api_action == "asset-get" || cfg.cu.api_action == "asset-update") detail::ValidateAssetResponse(response);
            return response.body;

            }
        }
    }
}
