#include <algorithm>
#include <cctype>
#include <filesystem>
#include <ios>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/url.hpp>

#include "config.hpp"
#include "cu_api.hpp"
#include "cu_asset_api_internal.hpp"
#include "cu_manage_asset_api_internal.hpp"
#include "http.hpp"
#include "cu_manage_validation_internal.hpp"

namespace hermit
{
    namespace cu
    {
        namespace detail
        {
            bool ConfigureManageAssetApiAction(const Config& cfg, nlohmann::json& body, public_api::HttpMethod& method,
                std::string& target, std::string& raw_body, std::string& multipart_content_type,
                const filesystem::FileReader& reader)
            {
                if (cfg.cu.api_action == "asset-hash-exists")
                {
                    const std::string hash{ detail::NormalizeAssetHash(cfg.cu.api_asset_hash) };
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
                            body[key] = detail::NormalizeAssetHash(value.get<std::string>());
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
                            { return !detail::IsCanonicalComfyUuid(item.get_ref<const std::string&>()); }))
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
                    if (!detail::IsCanonicalComfyUuid(cfg.cu.api_task_id)) throw std::invalid_argument{ "ComfyUI asset export task ID must be a UUID" };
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
                    if (!detail::IsSafeComfyExportName(cfg.cu.api_export_name)) throw std::invalid_argument{ "ComfyUI export name must be a .zip filename" };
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
                        body["tags"] = detail::NormalizeAssetMutationTags(body.at("tags"));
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
                    const std::filesystem::path file_path{ cfg.cu.upload_file.empty()
                        ? std::filesystem::path{} : filesystem::StringToPathByConfig(cfg.cu.upload_file, cfg) };
                    const std::string file_data{ cfg.cu.upload_file.empty() ? "" : reader(file_path, std::ios::binary) };
                    const std::string boundary{ GenerateBoundary() };
                    raw_body = detail::MakeAssetBody(file_data, cfg.cu.upload_file.empty() ? "" : file_path.filename().string(), boundary, body);
                    multipart_content_type = MakeImageContentType(boundary);
                    target = "/api/assets";
                    method = public_api::HttpMethod::kPost;
                }
                else return false;
                return true;
            }
        }
    }
}