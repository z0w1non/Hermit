#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "errors.hpp"
#include "filesystem.hpp"
#include "cu_api.hpp"
#include "cu_asset_api_internal.hpp"
#include "cu_manage_api_internal.hpp"
#include "cu_manage_asset_api_internal.hpp"
#include "cu_manage_validation_internal.hpp"
#include "http.hpp"
#include "json_object_keys_internal.hpp"
#include "log.hpp"
#include "path_segment_internal.hpp"
#include "public_http_adapter.hpp"
#include "string_utils.hpp"

namespace hermit
{
    namespace cu
    {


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
                body = hermit::internal::ParseJsonWithUniqueKeys(cfg.cu.api_options);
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
                if (!detail::IsSafeApiPath(target))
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
                if (!detail::IsSafeUserdataPath(path) || separator == std::string_view::npos || separator + 1 >= path.size())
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
                    || body.at("username").get_ref<const std::string&>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui user-create requires --comfyui-api-options username as a non-empty string" });
                }
                target = "/users";
            }
            else if (cfg.cu.api_action == "settings-get" || settings_set)
            {
                if (!cfg.cu.api_setting_id.empty() && !hermit::internal::IsSafeIdentifierSegment(cfg.cu.api_setting_id))
                    throw std::invalid_argument{ "ComfyUI setting ID contains an unsafe path component" };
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
                    if (!hermit::internal::IsSafeIdentifierSegment(cfg.cu.api_subgraph_id))
                        throw std::invalid_argument{ "ComfyUI subgraph ID contains an unsafe path component" };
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
                constexpr auto allowed_fields{ std::to_array<std::string_view>({ "dir", "recurse", "full_info", "split", "path" }) };
                UrlParamsSetter params{ url };
                for (const auto& [key, value] : body.items())
                {
                    const bool is_path{ legacy ? key == "dir" : key == "path" };
                    if ((legacy ? key == "path" : key != "path")
                        || std::ranges::find(allowed_fields, key) == allowed_fields.end()
                        || (is_path ? !value.is_string() : (!value.is_string() && !value.is_boolean())))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfyui userdata listing requires string dir/path and string or boolean recurse/full_info/split fields" });
                    }
                    if (value.is_string()) params(key, std::string_view{ value.get_ref<const std::string&>() });
                    else params(key, value.get<bool>());
                }
                if (legacy && (!body.contains("dir") || body.at("dir").get_ref<const std::string&>().empty()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui userdata-list requires --comfyui-api-options dir" });
                }
                if (body.contains(legacy ? "dir" : "path")
                    && !detail::IsSafeUserdataPath(body.at(legacy ? "dir" : "path").get_ref<const std::string&>(), !legacy))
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
                if (!detail::IsSafeUserdataPath(cfg.cu.userdata_path))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "ComfyUI userdata operations require a relative --comfyui-userdata-path without traversal" });
                }
                if (move && !detail::IsSafeUserdataPath(cfg.cu.userdata_destination))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui userdata-move requires a safe relative --comfyui-userdata-destination" });
                }
                const bool query_supported{ cfg.cu.api_action == "userdata-put" || move };
                constexpr auto allowed_fields{ std::to_array<std::string_view>({ "full_info", "overwrite" }) };
                for (const auto& [key, value] : body.items())
                {
                    if (!query_supported || std::ranges::find(allowed_fields, key) == allowed_fields.end()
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
                    if (value.is_string()) params(key, std::string_view{ value.get_ref<const std::string&>() });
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
                static constexpr auto allowed_fields{ std::to_array<std::string_view>({ "status", "workflow_id", "sort_by", "sort_order", "limit", "offset" }) };
                boost::urls::url url{};
                url.set_path("/api/jobs");
                UrlParamsSetter params{ url };
                for (const auto& [key, value] : body.items())
                {
                    if (std::ranges::find(allowed_fields, key) == allowed_fields.end()
                        || ((key == "limit" || key == "offset") ? !value.is_number_integer() : !value.is_string()))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfyui jobs accepts status/workflow_id/sort_by/sort_order strings and integer limit/offset fields" });
                    }
                    if (value.is_string()) params(key, std::string_view{ value.get_ref<const std::string&>() });
                    else params(key, value.get<std::int64_t>());
                }
                method = public_api::HttpMethod::kGet;
                target = url.encoded_target();
            }
            else if (cfg.cu.api_action == "job" || cfg.cu.api_action == "job-cancel")
            {
                if (!hermit::internal::IsSafeIdentifierSegment(cfg.cu.api_prompt_id))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui job operations require a safe --comfyui-prompt-id" });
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
                    || body.at("job_ids").empty() || body.at("job_ids").size() > 100U
                    || std::any_of(body.at("job_ids").begin(), body.at("job_ids").end(), [](const nlohmann::json& id)
                        { return !id.is_string() || !detail::IsCanonicalComfyUuid(id.get_ref<const std::string&>()); }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui jobs-cancel requires 1 to 100 UUIDs in --comfyui-api-options job_ids" });
                }
                target = "/api/jobs/cancel";
            }
            else if (cfg.cu.api_action == "view" || cfg.cu.api_action == "view-metadata")
            {
                const bool metadata{ cfg.cu.api_action == "view-metadata" };
                constexpr auto allowed_fields{ std::to_array<std::string_view>({ "filename", "type", "subfolder", "preview", "channel" }) };
                if (!body.contains("filename") || !body.at("filename").is_string()
                    || body.at("filename").get_ref<const std::string&>().empty())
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
                        if (std::ranges::find(allowed_fields, key) == allowed_fields.end()
                            || !value.is_string())
                        {
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "comfyui view options accept string filename/type/subfolder/preview/channel fields" });
                        }
                    }
                }
                UrlParamsSetter params{ url };
                for (const auto& [key, value] : body.items()) params(key, std::string_view{ value.get_ref<const std::string&>() });
                method = public_api::HttpMethod::kGet;
                target = url.encoded_target();
            }
            else if (detail::ConfigureManageAssetApiAction(cfg, body, method, target, raw_body, multipart_content_type, reader)) {}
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
                        || body.at("original_ref").at("filename").get_ref<const std::string&>().empty())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfyui upload-mask requires --comfyui-api-options original_ref.filename" });
                    }
                    const std::string& original_filename{ body.at("original_ref").at("filename").get_ref<const std::string&>() };
                    if (original_filename.find("..") != std::string::npos
                        || original_filename.find('/') != std::string::npos
                        || original_filename.find('\\') != std::string::npos)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfyui upload-mask original_ref.filename must be a filename without path traversal" });
                    }
                    if (body.contains("original_ref") && body.at("original_ref").contains("subfolder")
                        && (!body.at("original_ref").at("subfolder").is_string()
                            || body.at("original_ref").at("subfolder").get_ref<const std::string&>().find("..") != std::string::npos
                            || body.at("original_ref").at("subfolder").get_ref<const std::string&>().find('\\') != std::string::npos
                            || (!body.at("original_ref").at("subfolder").get_ref<const std::string&>().empty()
                                && body.at("original_ref").at("subfolder").get_ref<const std::string&>().front() == '/')))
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
                if (!cfg.cu.api_node_class.empty() && !hermit::internal::IsSafeIdentifierSegment(cfg.cu.api_node_class))
                    throw std::invalid_argument{ "ComfyUI node class must not contain dot segments or control characters" };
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
                    if (!hermit::internal::IsSafeIdentifierSegment(cfg.cu.api_model_folder))
                        throw std::invalid_argument{ "ComfyUI model folder must not contain dot segments or control characters" };
                    url.segments().push_back("models");
                    url.segments().push_back(cfg.cu.api_model_folder);
                }
                else if (cfg.cu.api_action == "embeddings") url.segments().push_back("embeddings");
                else if (cfg.cu.api_action == "extensions") url.segments().push_back("extensions");
                else url.segments().push_back("features");
                method = public_api::HttpMethod::kGet;
                target = url.encoded_path();
            }
            else if (cfg.cu.api_action == "deploy-summary" || cfg.cu.api_action == "deploy-bundle")
            {
                if (cfg.cu.api_prefix != "legacy" && !cfg.cu.api_prefix.empty() && cfg.cu.api_prefix != "api")
                    throw std::invalid_argument{ "deploy prefix" };
                if (cfg.cu.api_action == "deploy-summary")
                {
                    if (!cfg.cu.api_options.empty()) throw std::invalid_argument{ "deploy summary options" };
                    method = public_api::HttpMethod::kGet;
                    target = "/api/deploy/summary";
                }
                else
                {
                    for (const auto& [key, value] : body.items())
                    {
                        if ((key == "workflow" && !value.is_null() && !value.is_object())
                            || (key == "name" && !value.is_null() && (!value.is_string()
                                || std::count_if(value.get_ref<const std::string&>().begin(),
                                    value.get_ref<const std::string&>().end(), [](unsigned char c) { return (c & 0xc0) != 0x80; }) > 200))
                            || (key != "workflow" && key != "name"))
                            throw std::invalid_argument{ "deploy bundle options" };
                    }
                    target = "/api/deploy/bundle";
                }
            }
            else if (cfg.cu.api_action == "chat-files" || cfg.cu.api_action == "chat-history"
                || cfg.cu.api_action == "chat-waiting" || cfg.cu.api_action == "chat-create"
                || cfg.cu.api_action == "chat-input" || cfg.cu.api_action == "chat-reset")
            {
                const std::string& action{ cfg.cu.api_action };
                const bool query{ action == "chat-history" || action == "chat-waiting" };
                const bool files{ action == "chat-files" || action == "chat-create" };
                const char* field{ action == "chat-waiting" ? "client_id" : "filename" };
                if (action == "chat-files")
                {
                    if (!cfg.cu.api_options.empty()) throw std::invalid_argument{ "chat-files options" };
                }
                else
                {
                    const std::vector<std::string> fields{ action == "chat-input"
                        ? std::vector<std::string>{ "prompt_id", "request_id", "client_id", "text" }
                        : std::vector<std::string>{ field } };
                    for (const auto& key : fields)
                    {
                        if (!body.contains(key) || !body.at(key).is_string()
                            || (key != "text" && body.at(key).get_ref<const std::string&>().empty()))
                            throw std::invalid_argument{ "chat options" };
                    }
                    if (body.size() != fields.size()) throw std::invalid_argument{ "chat options" };
                }
                target = files ? "/chat/files" : action == "chat-history" ? "/chat/history"
                    : action == "chat-waiting" ? "/chat/waiting"
                    : action == "chat-input" ? "/chat/input" : "/chat/reset";
                method = query || action == "chat-files" ? public_api::HttpMethod::kGet : public_api::HttpMethod::kPost;
                if (query)
                {
                    boost::urls::url url{};
                    url.set_path(target);
                    UrlParamsSetter params{ url };
                    params(field, body.at(field).get<std::string>());
                    target = url.encoded_target();
                }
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
                if (!hermit::internal::IsSafeIdentifierSegment(cfg.cu.api_prompt_id))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfyui history-item requires a safe --comfyui-prompt-id" });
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
                        { return !id.is_string() || id.get_ref<const std::string&>().empty(); }))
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
                    "unsupported ComfyUI API action" });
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
            AddComfyApiHeaders(cfg, request);
            if (!cfg.cu.api_user_id.empty())
            {
                if (!detail::IsSafeComfyUserId(cfg.cu.api_user_id))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "--comfyui-user-id must contain only letters, digits, hyphens, and underscores" });
                }
                request.headers.emplace("comfy-user", cfg.cu.api_user_id);
            }
            if (cfg.cu.api_action == "userdata-put") request.content_type = "application/octet-stream";
            if (cfg.cu.api_action == "asset-hash-exists") request.accepted_status_codes = { 404 };
            if (settings_set) request.content_type = "application/json";
            if (cfg.cu.api_action == "asset-upload") request.content_type = multipart_content_type;
            const public_api::HttpResponseData response{ executor(request) };
            try { return detail::ValidateManageApiResponse(cfg, response); }
            catch (const nlohmann::json::exception&) { ThrowBackendResponse("ComfyUI returned invalid JSON"); }
            catch (const std::invalid_argument&) { ThrowBackendResponse("ComfyUI returned an invalid response"); }
            catch (const std::out_of_range&) { ThrowBackendResponse("ComfyUI returned an invalid response"); }
            catch (const std::runtime_error&) { ThrowBackendResponse("ComfyUI returned an invalid response"); }
        }


    } // namespace cu
} // namespace hermit
