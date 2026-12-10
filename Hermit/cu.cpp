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

#include "nlohmann/json.hpp"

#include "errors.hpp"
#include "cu_manage_validation_internal.hpp"
#include "filesystem.hpp"
#include "cu_upload_api.hpp"
#include "http.hpp"
#include "log.hpp"
#include "public_http_adapter.hpp"
#include "string_utils.hpp"
#include "tcp.hpp"

namespace hermit
{
    namespace cu
    {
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

            const public_api::HttpExecutor http_executor{ public_api::MakeHttpExecutor(executor) };
            const nlohmann::json fields{ { "overwrite", overwrite } };
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            const nlohmann::json response_json = nlohmann::json::parse(
                UploadFile(cfg, image_path, target, fields, http_executor, reader));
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
            if (!cfg.cu.api_user_id.empty() && !detail::IsSafeComfyUserId(cfg.cu.api_user_id))
                throw CommandLineException{} << error_info::Description{
                    "--comfyui-user-id must contain only letters, digits, hyphens, and underscores" };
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
            AddComfyApiHeaders(cfg, request);
            if (!cfg.cu.api_user_id.empty()) request.headers.emplace("comfy-user", cfg.cu.api_user_id);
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

        bool ApiReturnsBinary(const CuParameters& parameters)
        {
            return parameters.api_action == "view" || parameters.api_action == "userdata-get" || parameters.api_action == "asset-content" || parameters.api_action == "model-preview"
                || parameters.api_action == "asset-export-download"
                || (parameters.api_action == "request" && parameters.api_raw_response);
        }
    } // namespace cu
} // namespace hermit
