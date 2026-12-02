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
                if (cfg.cu.api_headers.empty()) return;
                const nlohmann::json headers{ nlohmann::json::parse(cfg.cu.api_headers) };
                if (!headers.is_object()) throw std::invalid_argument{ "comfy request headers must be a JSON object" };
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
                        throw std::invalid_argument{ "comfy request contains a reserved or non-string header" };
                    }
                    const std::string header_value{ value.get<std::string>() };
                    if (std::any_of(header_value.begin(), header_value.end(), [](unsigned char character)
                        { return (character < 0x20 && character != '\t') || character == 0x7f; }))
                    {
                        throw std::invalid_argument{ "comfy request header contains an invalid control character" };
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
            nlohmann::json fields{ nlohmann::json::object() };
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
                    throw std::invalid_argument{ "ComfyUI asset upload requires a file or --cu-api-options hash" };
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
                const nlohmann::json result{ nlohmann::json::parse(response.body) };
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
            void ValidateAssetCreatedResponse(const public_api::HttpResponseData& response)
            {
                const nlohmann::json result{ nlohmann::json::parse(response.body) };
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
                    throw std::runtime_error{ "ComfyUI asset upload returned an invalid AssetCreated response" };
                }
                if ((response.status_code == 201 && !result.at("created_new").get<bool>())
                    || (response.status_code == 200 && result.at("created_new").get<bool>()))
                {
                    throw std::runtime_error{ "ComfyUI asset upload returned an inconsistent created_new status" };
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
            nlohmann::json response_json{ nlohmann::json::parse(response.body()) };

            return response_json.at("name").get<std::string>();
        }

        std::string UploadImage(const Config& cfg, std::string_view image_path, bool overwrite, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json fields{ { "overwrite", overwrite } };
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            const nlohmann::json response_json{ nlohmann::json::parse(
                UploadFile(cfg, image_path, cfg.cu.upload_image_target, fields, executor, reader)) };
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
            nlohmann::json body{ nlohmann::json::object() };
            const bool generic_request{ cfg.cu.api_action == "request" };
            if (!generic_request && !cfg.cu.api_options.empty())
            {
                body = nlohmann::json::parse(cfg.cu.api_options);
                if (!body.is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "--cu-api-options must be a JSON object" });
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
                else throw std::invalid_argument{ "comfy request method must be GET, POST, PUT, PATCH, DELETE, HEAD, or OPTIONS" };
                target = cfg.cu.api_path;
                if (!IsSafeApiPath(target))
                {
                    throw std::invalid_argument{ "comfy request path must be an absolute local path without traversal, fragment, or whitespace" };
                }
                if (!cfg.cu.api_body_file.empty() && !cfg.cu.api_options.empty())
                {
                    throw std::invalid_argument{ "comfy request accepts either --cu-api-options or --cu-api-body-file, not both" };
                }
                if (!cfg.cu.api_body_file.empty())
                {
                    if (!reader) throw std::invalid_argument{ "comfy request body file reader is required" };
                    const std::filesystem::path body_path{ filesystem::StringToPathByConfig(cfg.cu.api_body_file, cfg) };
                    raw_body = filesystem::ReadFileToString(body_path, std::ios::binary, reader);
                }
                else raw_body = cfg.cu.api_options;
                if (std::any_of(cfg.cu.api_content_type.begin(), cfg.cu.api_content_type.end(), [](unsigned char character)
                    { return character < 0x20 || character == 0x7f; }))
                {
                    throw std::invalid_argument{ "comfy request Content-Type contains a control character" };
                }
            }
            else if (cfg.cu.api_action == "system-stats" || cfg.cu.api_action == "default-workflow"
                || cfg.cu.api_action == "prompt-status" || cfg.cu.api_action == "workflow-templates"
                || cfg.cu.api_action == "i18n" || cfg.cu.api_action == "web-ui")
            {
                if (!cfg.cu.api_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfy system-stats and default-workflow do not accept --cu-api-options" });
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
                        "comfy template-file requires --cu-template-path module/relative-file without traversal" });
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
                        "comfy users does not accept --cu-api-options" });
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
                        "comfy user-create requires --cu-api-options username as a non-empty string" });
                }
                target = "/users";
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
                            "comfy userdata listing requires string dir/path and string or boolean recurse/full_info/split fields" });
                    }
                    if (value.is_string()) params(key, value.get<std::string>());
                    else params(key, value.get<bool>());
                }
                if (legacy && (!body.contains("dir") || body.at("dir").get<std::string>().empty()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfy userdata-list requires --cu-api-options dir" });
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
                        "ComfyUI userdata operations require a relative --cu-userdata-path without traversal" });
                }
                if (move && !IsSafeUserdataPath(cfg.cu.userdata_destination))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfy userdata-move requires a safe relative --cu-userdata-destination" });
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
                                "comfy userdata-put requires --cu-upload-file" });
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
                            "comfy jobs accepts status/workflow_id/sort_by/sort_order strings and integer limit/offset fields" });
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
                        "comfy job operations require --cu-prompt-id" });
                }
                if (!body.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfy job operations do not accept --cu-api-options" });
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
                        "comfy jobs-cancel requires --cu-api-options job_ids as an array of non-empty IDs" });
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
                        "comfy view operations require --cu-api-options filename" });
                }
                if (metadata && body.size() != 1)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfy view-metadata accepts only filename in --cu-api-options" });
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
                            "comfy view-metadata folder must be a single safe path segment" });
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
                                "comfy view options accept string filename/type/subfolder/preview/channel fields" });
                        }
                    }
                }
                UrlParamsSetter params{ url };
                for (const auto& [key, value] : body.items()) params(key, value.get<std::string>());
                method = public_api::HttpMethod::kGet;
                target = url.encoded_target();
            }
            else if (cfg.cu.api_action == "asset-get")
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
                target = url.encoded_target();
                method = public_api::HttpMethod::kGet;
            }            else if (cfg.cu.api_action == "asset-list")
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
                            { return !tag.is_string() || tag.get_ref<const std::string&>().empty(); }))
                            throw std::invalid_argument{ "ComfyUI asset list tag filters must be arrays of non-empty strings" };
                        for (const auto& tag : value) url.params().append({ { key, tag.get_ref<const std::string&>() } });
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
                        "ComfyUI upload requires --cu-upload-file" });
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
                            "comfy upload-mask requires --cu-api-options original_ref.filename" });
                    }
                    const std::string original_filename{ body.at("original_ref").at("filename").get<std::string>() };
                    if (original_filename.find("..") != std::string::npos
                        || original_filename.find('/') != std::string::npos
                        || original_filename.find('\\') != std::string::npos)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfy upload-mask original_ref.filename must be a filename without path traversal" });
                    }
                    if (body.contains("original_ref") && body.at("original_ref").contains("subfolder")
                        && (!body.at("original_ref").at("subfolder").is_string()
                            || body.at("original_ref").at("subfolder").get<std::string>().find("..") != std::string::npos
                            || body.at("original_ref").at("subfolder").get<std::string>().find('\\') != std::string::npos
                            || (!body.at("original_ref").at("subfolder").get<std::string>().empty()
                                && body.at("original_ref").at("subfolder").get<std::string>().front() == '/')))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfy upload-mask original_ref.subfolder must not contain path traversal" });
                    }
                }
                else if (body.contains("original_ref"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfy upload-image does not accept original_ref" });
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
                        "comfy queue does not accept --cu-api-options" });
                }
                method = public_api::HttpMethod::kGet;
                target = "/queue";
            }
            else if (cfg.cu.api_action == "object-info")
            {
                if (!cfg.cu.api_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfy object-info does not accept --cu-api-options" });
                }
                boost::urls::url url{};
                url.set_path("/");
                url.segments().push_back("object_info");
                if (!cfg.cu.api_node_class.empty()) url.segments().push_back(cfg.cu.api_node_class);
                method = public_api::HttpMethod::kGet;
                target = url.encoded_path();
            }
            else if (cfg.cu.api_action == "models" || cfg.cu.api_action == "models-folder"
                || cfg.cu.api_action == "embeddings" || cfg.cu.api_action == "extensions" || cfg.cu.api_action == "features")
            {
                if (!cfg.cu.api_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "ComfyUI listing actions do not accept --cu-api-options" });
                }
                boost::urls::url url{};
                url.set_path("/");
                if (cfg.cu.api_action == "models")
                {
                    if (!cfg.cu.api_model_folder.empty())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfy models does not accept --cu-model-folder; use models-folder" });
                    }
                    url.segments().push_back("models");
                }
                else if (cfg.cu.api_action == "models-folder")
                {
                    if (cfg.cu.api_model_folder.empty())
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfy models-folder requires --cu-model-folder" });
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
                            "comfy history options accept only integer max_items and offset fields" });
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
                        "comfy history-item requires --cu-prompt-id" });
                }
                if (!cfg.cu.api_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfy history-item does not accept --cu-api-options" });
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
                        "comfy history-update requires --cu-api-options" });
                }
                if (body.contains("clear") && !body.at("clear").is_boolean())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfy history-update clear must be a boolean" });
                }
                if (body.contains("delete"))
                {
                    const nlohmann::json& ids{ body.at("delete") };
                    if (!ids.is_array() || std::any_of(ids.begin(), ids.end(), [](const nlohmann::json& id)
                        { return !id.is_string() || id.get<std::string>().empty(); }))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "comfy history-update delete must be an array of non-empty prompt IDs" });
                    }
                }
                if (!body.contains("clear") && !body.contains("delete"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfy history-update requires clear or delete" });
                }
                target = "/history";
            }
            else if (cfg.cu.api_action == "queue-update")
            {
                target = "/queue";
                if (body.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "comfy queue-update requires --cu-api-options" });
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
                    "cu-api-prefix must be legacy or api" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.cu.host, cfg.cu.port, target,
                generic_request ? std::move(raw_body)
                    : method == public_api::HttpMethod::kGet || method == public_api::HttpMethod::kDelete
                    || cfg.cu.api_action == "userdata-move" ? ""
                    : cfg.cu.api_action == "userdata-put" || cfg.cu.api_action == "asset-upload" ? std::move(raw_body) : body.dump(), std::move(options)) };
            request.method = method;
            if (generic_request) request.content_type = cfg.cu.api_content_type;
            if (generic_request) AddComfyApiHeaders(cfg, request);
            if (!cfg.cu.api_user_id.empty())
            {
                if (!IsSafeComfyUserId(cfg.cu.api_user_id))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "--cu-user-id must contain only letters, digits, hyphens, and underscores" });
                }
                request.headers.emplace("comfy-user", cfg.cu.api_user_id);
            }
            if (cfg.cu.api_action == "userdata-put") request.content_type = "application/octet-stream";
            if (cfg.cu.api_action == "asset-upload") request.content_type = multipart_content_type;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (cfg.cu.api_action == "asset-upload") ValidateAssetCreatedResponse(response);
            if (cfg.cu.api_action == "asset-list") ValidateAssetListResponse(response);            if (cfg.cu.api_action == "asset-get")
            {
                const nlohmann::json asset{ nlohmann::json::parse(response.body) };
                if (response.status_code != 200 || !asset.is_object() || !asset.contains("id") || !asset.at("id").is_string()
                    || !asset.contains("name") || !asset.at("name").is_string()
                    || !asset.contains("created_at") || !asset.at("created_at").is_string()
                    || !asset.contains("updated_at") || !asset.at("updated_at").is_string()
                    || !asset.contains("tags") || !asset.at("tags").is_array()
                    || std::any_of(asset.at("tags").begin(), asset.at("tags").end(), [](const auto& tag) { return !tag.is_string(); })
                    || !asset.contains("user_metadata") || !asset.at("user_metadata").is_object())
                    throw std::runtime_error{ "ComfyUI asset detail returned an invalid Asset response" };
            }
            return response.body;
        }

        bool ApiReturnsBinary(const CuParameters& parameters)
        {
            return parameters.api_action == "view" || parameters.api_action == "userdata-get"
                || (parameters.api_action == "request" && parameters.api_raw_response);
        }
    } // namespace cu
} // namespace hermit
