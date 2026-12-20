#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/algorithm/hex.hpp>
#include <boost/url/encode.hpp>
#include <boost/url.hpp>
#include <boost/url/rfc/unreserved_chars.hpp>
#include <nlohmann/json.hpp>

#include "config.hpp"
#include "json_object_keys_internal.hpp"
#include "filesystem.hpp"
#include "public_http_api.hpp"
#include "sd_api_request_internal.hpp"
#include "sd_gradio_api.hpp"
#include "sd_gradio_api_internal.hpp"
#include "string_utils.hpp"

namespace hermit::sd
{
    namespace
    {
        class GradioComponentIndex
        {
        public:
            explicit GradioComponentIndex(const nlohmann::json& components) : components_(components)
            {
                for (const auto& component : components_)
                {
                    if (!component.is_object() || !component.contains("id")) continue;
                    const auto& id{ component.at("id") };
                    if (!IsIndexable(id))
                    {
                        indexed_ = false;
                        indexes_.clear();
                        return;
                    }
                    indexes_.emplace(id.get<std::int64_t>(), &component);
                }
            }

            const nlohmann::json* Find(const nlohmann::json& id) const
            {
                if (indexed_ && IsIndexable(id))
                {
                    const auto found{ indexes_.find(id.get<std::int64_t>()) };
                    return found == indexes_.end() ? nullptr : found->second;
                }
                for (const auto& component : components_)
                    if (component.is_object() && component.contains("id") && component.at("id") == id) return &component;
                return nullptr;
            }

        private:
            static bool IsIndexable(const nlohmann::json& id)
            {
                return id.is_number_integer() && (!id.is_number_unsigned()
                    || id.get<std::uint64_t>() <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()));
            }

            const nlohmann::json& components_;
            std::map<std::int64_t, const nlohmann::json*> indexes_;
            bool indexed_{ true };
        };
    }

    namespace internal
    {
        std::string NormalizeGradioPathPrefix(std::string_view configured_path_prefix)
        {
            std::string path_prefix{ configured_path_prefix };
            if (!path_prefix.empty())
            {
                if (path_prefix.front() != '/' || path_prefix.starts_with("//")
                    || path_prefix.find_first_of("?#\\") != std::string::npos
                    || !boost::urls::make_pct_string_view(path_prefix)
                    || std::any_of(path_prefix.begin(), path_prefix.end(), [](unsigned char character)
                        { return character <= 0x20 || character == 0x7f; }))
                {
                    throw std::invalid_argument{ "stable-diffusion-api gradio path prefix must be a local absolute path without query or fragment" };
                }
                const std::string decoded{ boost::urls::pct_string_view{ path_prefix }.decode() };
                if (decoded.starts_with("//") || decoded.find('\\') != std::string::npos
                    || std::any_of(decoded.begin(), decoded.end(), [](unsigned char character)
                        { return character < 0x20 || character == 0x7f; }))
                    throw std::invalid_argument{ "Gradio path prefix contains an unsafe encoded path" };
                std::size_t start{};
                while (start <= decoded.size())
                {
                    const std::size_t end{ decoded.find('/', start) };
                    const std::string_view segment{ decoded.data() + start,
                        (end == std::string::npos ? decoded.size() : end) - start };
                    if (segment == "." || segment == "..")
                        throw std::invalid_argument{ "Gradio path prefix must not contain traversal segments" };
                    if (end == std::string::npos) break;
                    start = end + 1;
                }
                while (path_prefix.size() > 1 && path_prefix.back() == '/') path_prefix.pop_back();
                if (path_prefix == "/") path_prefix.clear();
            }
            return path_prefix;
        }

    }

    static bool GradioSupportsQueuedWebsocket(const nlohmann::json& config)
    {
        const auto queue_iterator{ config.find("enable_queue") };
        if (queue_iterator == config.end()) return false;
        if (!queue_iterator->is_boolean()) throw std::invalid_argument{ "Gradio /config enable_queue must be a boolean" };
        if (!queue_iterator->get<bool>()) return false;
        const auto version_iterator{ config.find("version") };
        if (version_iterator == config.end() || !version_iterator->is_string()) return false;
        const std::string& version{ version_iterator->get_ref<const std::string&>() };
        const std::size_t separator{ version.find('.') };
        if (separator == std::string::npos) return false;
        int major{};
        const auto major_result{ std::from_chars(version.data(), version.data() + separator, major) };
        if (major_result.ec != std::errc{} || major_result.ptr != version.data() + separator) return false;
        const std::size_t minor_end{ version.find('.', separator + 1) };
        const std::string_view minor_text{ version.data() + separator + 1,
            (minor_end == std::string::npos ? version.size() : minor_end) - separator - 1 };
        int minor{};
        const auto minor_result{ std::from_chars(minor_text.data(), minor_text.data() + minor_text.size(), minor) };
        if (minor_result.ec != std::errc{} || minor_result.ptr != minor_text.data() + minor_text.size()) return false;
        return major > 3 || (major == 3 && minor >= 2);
    }

    std::string internal::MakeGradioSessionHash(std::string_view configured_session_hash)
    {
        if (!configured_session_hash.empty())
        {
            const bool valid{ std::all_of(configured_session_hash.begin(), configured_session_hash.end(), [](unsigned char character)
            {
                return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                    || (character >= '0' && character <= '9') || character == '-' || character == '_';
            }) };
            if (!valid) throw std::invalid_argument{ "stable-diffusion-api gradio session hash may contain only letters, digits, hyphen, and underscore" };
            return std::string{ configured_session_hash };
        }
        std::random_device random_device{};
        std::uniform_int_distribution<unsigned int> digit{ 0U, 15U };
        std::array<unsigned char, 16> bytes{};
        for (unsigned char& byte : bytes)
        {
            const unsigned int high{ digit(random_device) };
            const unsigned int low{ digit(random_device) };
            byte = static_cast<unsigned char>((high << 4) | low);
        }
        std::string session_hash{};
        session_hash.reserve(32);
        boost::algorithm::hex_lower(bytes.begin(), bytes.end(), std::back_inserter(session_hash));
        return session_hash;
    }

    bool internal::IsValidGradioUploadedPath(const nlohmann::json& value)
    {
        if (!value.is_string()) return false;
        const auto& path{ value.get_ref<const std::string&>() };
        try
        {
            static_cast<void>(EncodeGradioFilePath(path));
            return true;
        }
        catch (const std::invalid_argument&)
        {
            return false;
        }
    }

    std::string internal::EncodeGradioFilePath(std::string_view path)
    {
        if (path.empty() || path.starts_with("//") || path.starts_with("\\\\") || path.find("://") != std::string_view::npos
            || std::any_of(path.begin(), path.end(), [](unsigned char character)
                { return character < 0x20 || character == 0x7f; }))
            throw std::invalid_argument{ "Gradio output file path must identify a local server file" };
        std::size_t segment_start{};
        while (segment_start <= path.size())
        {
            const std::size_t segment_end{ path.find_first_of("/\\", segment_start) };
            const std::string_view segment{ path.data() + segment_start,
                (segment_end == std::string_view::npos ? path.size() : segment_end) - segment_start };
            if (segment == "." || segment == "..")
                throw std::invalid_argument{ "Gradio output file path must not contain traversal segments" };
            if (segment_end == std::string_view::npos) break;
            segment_start = segment_end + 1;
        }
        constexpr auto path_characters{ boost::urls::unreserved_chars + '/' };
        return boost::urls::encode(boost::core::string_view{ path.data(), path.size() }, path_characters);
    }

    public_api::HttpRequestData internal::BuildGradioApiRequest(const Config& cfg, std::string_view method,
        std::string target, std::string body, std::string content_type)
    {
        Config request_config{};
        request_config.timeout_connect = cfg.timeout_connect;
        request_config.timeout_request = cfg.timeout_request;
        request_config.http_headers = cfg.http_headers;
        request_config.stable_diffusion.host = cfg.stable_diffusion.host;
        request_config.stable_diffusion.port = cfg.stable_diffusion.port;
        request_config.stable_diffusion.api_method = method;
        request_config.stable_diffusion.api_path = std::move(target);
        request_config.stable_diffusion.api_content_type = std::move(content_type);
        if (request_config.stable_diffusion.api_content_type.starts_with("multipart/form-data; boundary="))
            request_config.stable_diffusion.api_body_file = "gradio-upload";
        else
            request_config.stable_diffusion.api_options = std::move(body);
        const filesystem::FileReader body_reader{ [&body](const std::filesystem::path&, std::ios_base::openmode)
        {
            return body;
        } };
        const filesystem::FileReader unused_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
        {
            return std::string{};
        } };
        return internal::BuildApiRequestData(request_config,
            request_config.stable_diffusion.api_body_file.empty() ? unused_reader : body_reader);
    }
    void CallGradioApi(const Config& cfg, const public_api::HttpExecutor& http_executor,
        const public_api::WebsocketSessionExecutor& websocket_executor,
        const public_api::HttpStreamExecutor& http_stream_executor,
        const public_api::WebsocketMessageHandler& handler, const filesystem::FileReader& file_reader,
        const public_api::BinaryStorage& binary_storage)
    {
        if (!http_executor || !websocket_executor || !handler)
            throw std::invalid_argument{ "stable-diffusion-api gradio HTTP executor, WebSocket executor, and handler are required" };
        if ((cfg.stable_diffusion.api_gradio_fn_index < 0 && cfg.stable_diffusion.api_gradio_api_name.empty())
            || (cfg.stable_diffusion.api_gradio_fn_index >= 0 && !cfg.stable_diffusion.api_gradio_api_name.empty()) || cfg.stable_diffusion.api_options.empty())
            throw std::invalid_argument{ "stable-diffusion-api gradio requires exactly one function index or API name and a JSON input array" };
        nlohmann::json inputs = hermit::internal::ParseJsonWithUniqueKeys(cfg.stable_diffusion.api_options);
        if (!inputs.is_array()) throw std::invalid_argument{ "stable-diffusion-api gradio inputs must be a JSON array" };
        if (!cfg.stable_diffusion.api_gradio_files.empty()
            && !hermit::internal::ParseJsonWithUniqueKeys(cfg.stable_diffusion.api_gradio_files).is_object())
            throw std::invalid_argument{ "stable-diffusion-api gradio files must be a JSON object" };

        const std::string path_prefix{ internal::NormalizeGradioPathPrefix(cfg.stable_diffusion.api_gradio_path_prefix) };
        const std::string session_hash{ internal::MakeGradioSessionHash(cfg.stable_diffusion.api_gradio_session_hash) };

        if (cfg.stable_diffusion.api_action == "gradio-call")
        {
            internal::CallModernGradioApi(cfg, http_executor, http_stream_executor, handler,
                file_reader, binary_storage, std::move(inputs), path_prefix);
            return;
        }
        const public_api::HttpRequestData config_request{ internal::BuildGradioApiRequest(cfg, "GET", path_prefix + "/config", {}, {}) };
        const public_api::HttpResponseData config_response{ http_executor(config_request) };
        public_api::EnsureSuccess(config_response);
        const nlohmann::json config = hermit::internal::ParseJsonWithUniqueKeys(config_response.body);
        if (!config.is_object() || !config.contains("dependencies") || !config.at("dependencies").is_array())
            throw std::invalid_argument{ "Gradio /config response must contain a dependencies array" };
        const auto& dependencies{ config.at("dependencies") };
        std::size_t function_index{};
        if (!cfg.stable_diffusion.api_gradio_api_name.empty())
        {
            bool found{};
            for (std::size_t dependency_index{}; dependency_index < dependencies.size(); ++dependency_index)
            {
                const nlohmann::json& candidate{ dependencies.at(dependency_index) };
                if (!candidate.is_object() || !candidate.contains("api_name") || !candidate.at("api_name").is_string()
                    || candidate.at("api_name").get<std::string>() != cfg.stable_diffusion.api_gradio_api_name)
                    continue;
                if (found)
                    throw std::invalid_argument{ "stable-diffusion-api gradio API name matches multiple server dependencies" };
                function_index = dependency_index;
                found = true;
            }
            if (!found)
                throw std::invalid_argument{ "stable-diffusion-api gradio API name is not present in the server dependencies" };
        }
        else
        {
            function_index = static_cast<std::size_t>(cfg.stable_diffusion.api_gradio_fn_index);
            if (function_index >= dependencies.size())
                throw std::invalid_argument{ "stable-diffusion-api gradio function index is not present in the server dependencies" };
        }
        if (!dependencies.at(function_index).is_object())
            throw std::invalid_argument{ "stable-diffusion-api gradio function index is not present in the server dependencies" };
        const nlohmann::json& dependency{ dependencies.at(function_index) };
        if (!dependency.contains("inputs") || !dependency.at("inputs").is_array())
            throw std::invalid_argument{ "Gradio dependency inputs must be an array" };
        if (!dependency.contains("backend_fn") || !dependency.at("backend_fn").is_boolean()
            || !dependency.at("backend_fn").get<bool>())
        {
            throw std::invalid_argument{ "stable-diffusion-api gradio function index does not refer to a backend function" };
        }
        if (dependency.contains("api_name") && dependency.at("api_name").is_boolean()
            && !dependency.at("api_name").get<bool>())
        {
            throw std::invalid_argument{ "stable-diffusion-api gradio function index is not exposed as an API endpoint" };
        }
        if (dependency.contains("queue") && !dependency.at("queue").is_boolean() && !dependency.at("queue").is_null())
            throw std::invalid_argument{ "Gradio dependency queue field must be a boolean or null" };
        const bool dependency_uses_queue{ !dependency.contains("queue") || dependency.at("queue").is_null()
            || dependency.at("queue").get<bool>() };
        const bool use_websocket{ GradioSupportsQueuedWebsocket(config) && dependency_uses_queue };
        const auto get_serializer_kind{ [](std::string_view component_type, std::string_view component_serializer)
        {
            if (component_type == "file" || component_type == "uploadbutton") return std::string{ "upload" };
            if (component_serializer == "ImgSerializable" || (component_serializer.empty() && component_type == "image"))
                return std::string{ "image" };
            if (component_serializer == "VideoSerializable" || (component_serializer.empty() && component_type == "video"))
                return std::string{ "video" };
            if (component_serializer == "FileSerializable" || component_serializer == "File" || component_serializer == "UploadButton"
                || (component_serializer.empty() && (component_type == "audio" || component_type == "model3d")))
                return std::string{ "file" };
            if (component_serializer == "GallerySerializable" || (component_serializer.empty() && component_type == "gallery"))
                return std::string{ "gallery" };
            if (component_serializer == "JSONSerializable"
                || (component_serializer.empty() && (component_type == "dataframe" || component_type == "timeseries"
                    || component_type == "label" || component_type == "highlightedtext" || component_type == "json"
                    || component_type == "chatbot" || component_type == "plot" || component_type == "barplot"
                    || component_type == "lineplot" || component_type == "scatterplot" || component_type == "annotatedimage")))
                return std::string{ "json" };
            return std::string{};
        } };
        const auto deserialize_outputs{ [&](nlohmann::json& output_data)
        {
            if (cfg.stable_diffusion.api_gradio_output_dir.empty()) return;
            if (!binary_storage) throw std::invalid_argument{ "stable-diffusion-api gradio output directory requires binary storage" };
            if (!dependency.contains("outputs") || !dependency.at("outputs").is_array()
                || !config.contains("components") || !config.at("components").is_array())
                throw std::invalid_argument{ "Gradio output deserialization requires dependency outputs and components" };
            const auto extension_for{ [](std::string_view hint, std::string_view mime_type)
            {
                std::string extension{};
                const std::size_t dot_position{ hint.find_last_of('.') };
                if (dot_position != std::string_view::npos && dot_position + 1 < hint.size())
                {
                    for (const unsigned char character : hint.substr(dot_position + 1))
                    {
                        if (extension.size() == 10 || !((character >= 'a' && character <= 'z')
                            || (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9'))) break;
                        extension.push_back(static_cast<char>(std::tolower(character)));
                    }
                }
                if (!extension.empty()) return extension;
                const std::size_t mime_end{ mime_type.find_first_of(";,") };
                const std::string_view mime{ mime_type.substr(0, mime_end) };
                if (mime == "image/jpeg") return std::string{ "jpg" };
                const std::size_t slash{ mime.find('/') };
                if (slash != std::string_view::npos && slash + 1 < mime.size()) return std::string{ mime.substr(slash + 1) };
                return std::string{ "bin" };
            } };
            const auto save_bytes{ [&](std::size_t output_index, std::string_view item_suffix, std::string_view extension,
                std::string_view bytes, std::string_view output_base)
            {
                const std::string relative_base{ output_base.empty()
                    ? cfg.stable_diffusion.api_gradio_output_dir + "/gradio-output-" + std::to_string(output_index) + std::string{ item_suffix }
                    : std::string{ output_base } };
                const std::string relative_path{ relative_base + "." + std::string{ extension } };
                binary_storage(relative_path, bytes);
                return relative_path;
            } };
            const auto save_data_uri{ [&](std::size_t output_index, std::string_view item_suffix, const nlohmann::json& value,
                std::string_view output_base) -> nlohmann::json
            {
                if (value.is_null() || (value.is_string() && value.get_ref<const std::string&>().empty())) return nullptr;
                if (!value.is_string()) throw std::invalid_argument{ "Gradio serialized output must be a data URI string" };
                const std::string& data_uri{ value.get_ref<const std::string&>() };
                const std::size_t comma_position{ data_uri.find(',') };
                if (!data_uri.starts_with("data:") || comma_position == std::string::npos
                    || data_uri.substr(0, comma_position).find(";base64") == std::string::npos)
                    throw std::invalid_argument{ "Gradio output data URI must contain base64 data" };
                const std::string mime_type{ data_uri.substr(5, data_uri.find(';') - 5) };
                const std::string bytes{ string_utils::Base64Decode(std::string_view{ data_uri }.substr(comma_position + 1)) };
                return save_bytes(output_index, item_suffix, extension_for({}, mime_type), bytes, output_base);
            } };
            const auto save_file_data{ [&](std::size_t output_index, std::string_view item_suffix, const nlohmann::json& value,
                std::string_view output_base) -> nlohmann::json
            {
                if (value.is_null() || (value.is_string() && value.get_ref<const std::string&>().empty())) return nullptr;
                if (value.is_string())
                {
                    const std::string& encoded_data{ value.get_ref<const std::string&>() };
                    if (encoded_data.starts_with("data:")) return save_data_uri(output_index, item_suffix, value, output_base);
                    const std::string bytes{ string_utils::Base64Decode(encoded_data) };
                    return save_bytes(output_index, item_suffix, "bin", bytes, output_base);
                }
                if (!value.is_object()) throw std::invalid_argument{ "Gradio FileData output must be an object" };
                if (value.contains("is_stream"))
                {
                    if (!value.at("is_stream").is_boolean())
                        throw std::invalid_argument{ "Gradio FileData is_stream field must be a boolean" };
                    if (value.at("is_stream").get<bool>())
                    {
                        if (!http_stream_executor || !value.contains("name") || !value.at("name").is_string())
                            throw std::invalid_argument{ "Gradio streamed FileData requires a name and HTTP stream executor" };
                        const std::string& stream_name{ value.at("name").get_ref<const std::string&>() };
                        const std::size_t first_separator{ stream_name.find('/') };
                        const std::size_t second_separator{ stream_name.find('/', first_separator == std::string::npos
                            ? stream_name.size() : first_separator + 1) };
                        const auto is_decimal{ [](std::string_view number)
                        {
                            return !number.empty() && std::all_of(number.begin(), number.end(), [](unsigned char character)
                                { return character >= '0' && character <= '9'; });
                        } };
                        if (first_separator == std::string::npos || second_separator == std::string::npos
                            || stream_name.substr(0, first_separator) != session_hash
                            || stream_name.find('/', second_separator + 1) != std::string::npos
                            || !is_decimal(std::string_view{ stream_name }.substr(first_separator + 1,
                                second_separator - first_separator - 1))
                            || !is_decimal(std::string_view{ stream_name }.substr(second_separator + 1)))
                        {
                            throw std::invalid_argument{ "Gradio streamed FileData name must be session_hash/run/component_id" };
                        }
                        std::string streamed_bytes{};
                        const public_api::HttpRequestData stream_request{ internal::BuildGradioApiRequest(cfg, "GET",
                            path_prefix + "/stream/" + stream_name, {}, {}) };
                        const public_api::HttpStreamResponseData stream_response{ http_stream_executor(stream_request,
                            [&](std::string_view chunk)
                            {
                                streamed_bytes.append(chunk);
                                return true;
                            }) };
                        public_api::EnsureSuccess({ stream_response.status_code, {}, stream_response.content_type, false, stream_response.headers });
                        const std::string hint{ value.contains("orig_name") && value.at("orig_name").is_string()
                            ? value.at("orig_name").get<std::string>() : std::string{} };
                        return save_bytes(output_index, item_suffix, extension_for(hint, {}), streamed_bytes, output_base);
                    }
                }
                if (!value.contains("is_file") || !value.at("is_file").is_boolean())
                    throw std::invalid_argument{ "Gradio FileData output must contain a boolean is_file" };
                if (value.at("is_file").get<bool>())
                {
                    if (!value.contains("name") || !value.at("name").is_string())
                        throw std::invalid_argument{ "Gradio FileData output must contain a server path name" };
                    const std::string& server_path{ value.at("name").get_ref<const std::string&>() };
                    const std::string target{ path_prefix + "/file=" + internal::EncodeGradioFilePath(server_path) };
                    const public_api::HttpRequestData file_request{ internal::BuildGradioApiRequest(cfg, "GET", target, {}, {}) };
                    const public_api::HttpResponseData file_response{ http_executor(file_request) };
                    public_api::EnsureSuccess(file_response);
                    const std::string hint{ value.contains("orig_name") && value.at("orig_name").is_string()
                        ? value.at("orig_name").get<std::string>() : server_path };
                    return save_bytes(output_index, item_suffix, extension_for(hint, {}), file_response.body, output_base);
                }
                if (!value.contains("data") || !value.at("data").is_string())
                    throw std::invalid_argument{ "inline Gradio FileData output must contain a data URI" };
                return save_data_uri(output_index, item_suffix, value.at("data"), output_base);
            } };
            const GradioComponentIndex components{ config.at("components") };
            for (std::size_t output_index{}; output_index < output_data.size()
                && output_index < dependency.at("outputs").size(); ++output_index)
            {
                const nlohmann::json& component_id{ dependency.at("outputs").at(output_index) };
                const auto* component_iterator{ components.Find(component_id) };
                if (!component_iterator || !component_iterator->contains("type")
                    || !component_iterator->at("type").is_string()) continue;
                std::string component_serializer{};
                if (component_iterator->contains("serializer") && component_iterator->at("serializer").is_string())
                    component_serializer = component_iterator->at("serializer").get<std::string>();
                const std::string serializer_kind{ get_serializer_kind(component_iterator->at("type").get_ref<const std::string&>(), component_serializer) };
                nlohmann::json& value{ output_data.at(output_index) };
                if (serializer_kind == "image") value = save_data_uri(output_index, {}, value, {});
                else if (serializer_kind == "file" || serializer_kind == "upload")
                {
                    if (value.is_array())
                    {
                        for (std::size_t item_index{}; item_index < value.size(); ++item_index)
                            value.at(item_index) = save_file_data(output_index, "-" + std::to_string(item_index), value.at(item_index), {});
                    }
                    else value = save_file_data(output_index, {}, value, {});
                }
                else if (serializer_kind == "video")
                {
                    if (!value.is_array() || value.empty()) throw std::invalid_argument{ "Gradio VideoSerializable output must be a non-empty array" };
                    value = save_file_data(output_index, {}, value.at(0), {});
                }
                else if (serializer_kind == "json")
                    value = save_bytes(output_index, {}, "json", value.dump(2), {});
                else if (serializer_kind == "gallery")
                {
                    if (value.is_null()) continue;
                    if (!value.is_array()) throw std::invalid_argument{ "Gradio GallerySerializable output must be an array" };
                    const std::string gallery_path{ cfg.stable_diffusion.api_gradio_output_dir + "/gradio-output-" + std::to_string(output_index) };
                    nlohmann::json captions = nlohmann::json::object();
                    for (std::size_t image_index{}; image_index < value.size(); ++image_index)
                    {
                        const nlohmann::json& item{ value.at(image_index) };
                        const nlohmann::json* image_value{ &item };
                        nlohmann::json caption{};
                        if (item.is_array())
                        {
                            if (item.size() != 2) throw std::invalid_argument{ "Gradio gallery item must contain an image and caption" };
                            image_value = &item.at(0);
                            caption = item.at(1);
                        }
                        const std::string image_base{ gallery_path + "/image-" + std::to_string(image_index) };
                        const nlohmann::json saved_image = save_file_data(output_index, {}, *image_value, image_base);
                        if (saved_image.is_string()) captions[saved_image.get<std::string>()] = std::move(caption);
                    }
                    binary_storage(gallery_path + "/captions.json", captions.dump(2));
                    value = gallery_path;
                }
            }
        } };
        struct GradioFileInput
        {
            std::size_t input_index{};
            std::vector<std::string> paths;
            std::string serializer;
        };
        std::vector<GradioFileInput> file_inputs;
        if (!cfg.stable_diffusion.api_gradio_files.empty())
        {
            if (!file_reader) throw std::invalid_argument{ "stable-diffusion-api gradio file input requires a file reader" };
            const nlohmann::json files = hermit::internal::ParseJsonWithUniqueKeys(cfg.stable_diffusion.api_gradio_files);
            if (!files.is_object()) throw std::invalid_argument{ "stable-diffusion-api gradio files must be a JSON object" };
            if (!config.contains("components") || !config.at("components").is_array())
                throw std::invalid_argument{ "Gradio /config response must contain components to validate file inputs" };
            const GradioComponentIndex components{ config.at("components") };
            std::set<std::size_t> seen_indexes;
            for (const auto& [input_index_text, file_values] : files.items())
            {
                std::size_t input_index{};
                const auto index_result{ std::from_chars(input_index_text.data(), input_index_text.data() + input_index_text.size(), input_index) };
                if (input_index_text.empty() || index_result.ec != std::errc{}
                    || index_result.ptr != input_index_text.data() + input_index_text.size()
                    || input_index >= inputs.size() || input_index >= dependency.at("inputs").size()
                    || !seen_indexes.insert(input_index).second)
                {
                    throw std::invalid_argument{ "stable-diffusion-api gradio file input index is invalid or out of range" };
                }
                const nlohmann::json& component_id{ dependency.at("inputs").at(input_index) };
                const auto* component_iterator{ components.Find(component_id) };
                if (!component_iterator || !component_iterator->contains("type")
                    || !component_iterator->at("type").is_string())
                {
                    throw std::invalid_argument{ "stable-diffusion-api gradio file input index must identify a configured component" };
                }
                const std::string& component_type{ component_iterator->at("type").get_ref<const std::string&>() };
                std::string component_serializer{};
                if (component_iterator->contains("serializer"))
                {
                    if (!component_iterator->at("serializer").is_string())
                        throw std::invalid_argument{ "Gradio component serializer must be a string" };
                    component_serializer = component_iterator->at("serializer").get<std::string>();
                }
                std::string serializer_kind{ get_serializer_kind(component_type, component_serializer) };
                if (serializer_kind.empty())
                    throw std::invalid_argument{ "stable-diffusion-api gradio file input component uses an unsupported Gradio serializer" };
                GradioFileInput file_input;
                file_input.input_index = input_index;
                file_input.serializer = std::move(serializer_kind);
                if (file_values.is_string()) file_input.paths.push_back(file_values.get<std::string>());
                else if (file_values.is_array())
                {
                    for (const auto& path : file_values)
                    {
                        if (!path.is_string()) throw std::invalid_argument{ "stable-diffusion-api gradio file paths must be strings" };
                        file_input.paths.push_back(path.get<std::string>());
                    }
                }
                else throw std::invalid_argument{ "stable-diffusion-api gradio file inputs must be paths or arrays of paths" };
                if (file_input.paths.empty() || std::any_of(file_input.paths.begin(), file_input.paths.end(),
                    [](const std::string& path) { return path.empty(); }))
                {
                    throw std::invalid_argument{ "stable-diffusion-api gradio file input paths must not be empty" };
                }
                if ((file_input.serializer == "image" || file_input.serializer == "video" || file_input.serializer == "json"
                    || file_input.serializer == "gallery")
                    && file_input.paths.size() != 1)
                {
                    throw std::invalid_argument{ "this Gradio component serializer accepts exactly one input file" };
                }
                file_inputs.push_back(std::move(file_input));
            }
        }
        if (!file_inputs.empty())
        {
            constexpr std::string_view kBoundaryPrefix{ "----HermitGradio" };
            const std::string boundary{ std::string{ kBoundaryPrefix } + session_hash };
            std::string multipart_body{};
            std::vector<std::string> upload_original_names{};
            std::vector<const GradioFileInput*> upload_inputs{};
            const auto to_utf8{ [](const std::u8string& value)
            {
                return std::string{ reinterpret_cast<const char*>(value.data()), value.size() };
            } };
            const auto mime_type_for{ [](const std::filesystem::path& path)
            {
                std::string extension{ path.extension().string() };
                std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                });
                if (extension == ".png") return std::string{ "image/png" };
                if (extension == ".jpg" || extension == ".jpeg") return std::string{ "image/jpeg" };
                if (extension == ".gif") return std::string{ "image/gif" };
                if (extension == ".webp") return std::string{ "image/webp" };
                if (extension == ".bmp") return std::string{ "image/bmp" };
                if (extension == ".tif" || extension == ".tiff") return std::string{ "image/tiff" };
                if (extension == ".wav") return std::string{ "audio/wav" };
                if (extension == ".mp3") return std::string{ "audio/mpeg" };
                if (extension == ".m4a") return std::string{ "audio/mp4" };
                if (extension == ".ogg") return std::string{ "audio/ogg" };
                if (extension == ".opus") return std::string{ "audio/opus" };
                if (extension == ".flac") return std::string{ "audio/flac" };
                if (extension == ".mp4") return std::string{ "video/mp4" };
                if (extension == ".webm") return std::string{ "video/webm" };
                if (extension == ".mov") return std::string{ "video/quicktime" };
                if (extension == ".json") return std::string{ "application/json" };
                return std::string{};
            } };
            for (const GradioFileInput& file_input : file_inputs)
            {
                if (file_input.serializer != "upload") continue;
                upload_inputs.push_back(&file_input);
                for (const std::string& file_name : file_input.paths)
                {
                    const std::filesystem::path path{ filesystem::StringToPathByConfig(file_name, cfg) };
                    const std::string original_name{ to_utf8(path.filename().u8string()) };
                    if (original_name.empty() || std::any_of(original_name.begin(), original_name.end(), [](unsigned char character)
                        { return character < 0x20 || character == 0x7f; }))
                    {
                        throw std::invalid_argument{ "Gradio upload filename is empty or contains control characters" };
                    }
                    std::string escaped_filename{};
                    for (const char character : original_name)
                    {
                        if (character == '"' || character == '\\') escaped_filename.push_back('\\');
                        escaped_filename.push_back(character);
                    }
                    multipart_body += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"files\"; filename=\""
                        + escaped_filename + "\"\r\nContent-Type: application/octet-stream\r\n\r\n";
                    multipart_body += file_reader(path, std::ios::binary);
                    multipart_body += "\r\n";
                    upload_original_names.push_back(original_name);
                }
            }
            if (!upload_inputs.empty())
            {
                multipart_body += "--" + boundary + "--\r\n";
                const public_api::HttpRequestData upload_request{ internal::BuildGradioApiRequest(cfg, "POST", path_prefix + "/upload",
                    std::move(multipart_body), "multipart/form-data; boundary=" + boundary) };
                const public_api::HttpResponseData upload_response{ http_executor(upload_request) };
                public_api::EnsureSuccess(upload_response);
            const nlohmann::json uploaded_paths = hermit::internal::ParseJsonWithUniqueKeys(upload_response.body);
                if (!uploaded_paths.is_array() || uploaded_paths.size() != upload_original_names.size()
                    || std::any_of(uploaded_paths.begin(), uploaded_paths.end(), [](const nlohmann::json& value)
                        { return !internal::IsValidGradioUploadedPath(value); }))
                {
                    throw std::invalid_argument{ "Gradio /upload response must contain one valid path per uploaded file" };
                }
                std::size_t uploaded_index{};
                for (const GradioFileInput* file_input : upload_inputs)
                {
                    nlohmann::json metadata = nlohmann::json::array();
                    for (std::size_t file_index{}; file_index < file_input->paths.size(); ++file_index, ++uploaded_index)
                    {
                        metadata.push_back({ { "is_file", true }, { "name", uploaded_paths.at(uploaded_index) },
                            { "orig_name", upload_original_names.at(uploaded_index) }, { "data", nullptr } });
                    }
                    inputs[file_input->input_index] = file_input->paths.size() == 1 ? metadata.at(0) : metadata;
                }
            }
            for (const GradioFileInput& file_input : file_inputs)
            {
                if (file_input.serializer == "upload") continue;
                if (file_input.serializer == "gallery")
                {
                    const std::filesystem::path gallery_path{ filesystem::StringToPathByConfig(file_input.paths.at(0), cfg) };
                    const std::filesystem::path captions_path{ gallery_path / "captions.json" };
                    const nlohmann::ordered_json captions = hermit::internal::ParseOrderedJsonWithUniqueKeys(
                        file_reader(captions_path, std::ios::binary));
                    if (!captions.is_object()) throw std::invalid_argument{ "Gradio GallerySerializable captions.json must contain an object" };
                    nlohmann::json gallery_items = nlohmann::json::array();
                    for (const auto& [image_path_text, caption] : captions.items())
                    {
                        if (image_path_text.empty()) throw std::invalid_argument{ "Gradio gallery image path must not be empty" };
                        const std::filesystem::path image_path{ filesystem::StringToPathByConfig(image_path_text, cfg) };
                        const std::string image_bytes{ file_reader(image_path, std::ios::binary) };
                        const std::string image_mime_type{ mime_type_for(image_path) };
                        const std::string image_data_uri{ "data:" + image_mime_type + ";base64," + string_utils::Base64Encode(image_bytes) };
                        const std::string image_name{ to_utf8(image_path.u8string()) };
                        const std::string original_name{ to_utf8(image_path.filename().u8string()) };
                        gallery_items.push_back(nlohmann::json::array({
                            nlohmann::json{ { "name", image_name }, { "data", image_data_uri },
                                { "orig_name", original_name }, { "is_file", false }, { "size", image_bytes.size() } },
                            caption
                        }));
                    }
                    inputs[file_input.input_index] = std::move(gallery_items);
                    continue;
                }
                nlohmann::json serialized_files = nlohmann::json::array();
                for (const std::string& file_name : file_input.paths)
                {
                    const std::filesystem::path path{ filesystem::StringToPathByConfig(file_name, cfg) };
                    const std::string original_name{ to_utf8(path.filename().u8string()) };
                    if (original_name.empty() || std::any_of(original_name.begin(), original_name.end(), [](unsigned char character)
                        { return character < 0x20 || character == 0x7f; }))
                    {
                        throw std::invalid_argument{ "Gradio input filename is empty or contains control characters" };
                    }
                    const std::string contents{ file_reader(path, std::ios::binary) };
                    if (file_input.serializer == "json")
                    {
                        inputs[file_input.input_index] = hermit::internal::ParseJsonWithUniqueKeys(contents);
                        continue;
                    }
                    const std::string mime_type{ mime_type_for(path) };
                    const std::string data_uri{ "data:" + mime_type + ";base64," + string_utils::Base64Encode(contents) };
                    if (file_input.serializer == "image")
                    {
                        inputs[file_input.input_index] = data_uri;
                        continue;
                    }
                    const std::u8string utf8_path{ path.u8string() };
                    nlohmann::json file_metadata{
                        { "name", to_utf8(utf8_path) }, { "data", data_uri }, { "orig_name", original_name },
                        { "is_file", false }, { "size", contents.size() }
                    };
                    serialized_files.push_back(std::move(file_metadata));
                }
                if (file_input.serializer == "image" || file_input.serializer == "json") continue;
                if (file_input.serializer == "video")
                    inputs[file_input.input_index] = nlohmann::json::array({ serialized_files.at(0), nullptr });
                else
                    inputs[file_input.input_index] = file_input.paths.size() == 1 ? serialized_files.at(0) : serialized_files;
            }
        }
        const nlohmann::json payload{ { "data", inputs }, { "fn_index", function_index }, { "session_hash", session_hash } };

        if (!use_websocket)
        {
            const public_api::HttpRequestData request{ internal::BuildGradioApiRequest(cfg, "POST", path_prefix + "/api/predict/", payload.dump(), "application/json") };
            const public_api::HttpResponseData response{ http_executor(request) };
            public_api::EnsureSuccess(response);
            nlohmann::json result = hermit::internal::ParseJsonWithUniqueKeys(response.body);
            if (!result.is_object() || !result.contains("data") || !result.at("data").is_array())
                throw std::invalid_argument{ "Gradio /api/predict response must contain a data array" };
            if (!cfg.stable_diffusion.api_gradio_output_dir.empty())
            {
                deserialize_outputs(result.at("data"));
                if (!handler({ result.dump(), false })) return;
            }
            else if (!handler({ response.body, false })) return;
            return;
        }

        nlohmann::json hash_payload{ { "fn_index", function_index }, { "session_hash", session_hash } };
        const std::string request_message{ payload.dump() };
        const std::string hash_message{ hash_payload.dump() };
        std::optional<std::string> pending_message;
        bool completed{};
        const public_api::HttpRequestData request{ internal::BuildGradioApiRequest(cfg, "GET", path_prefix + "/queue/join", {}, {}) };
        const public_api::WebsocketMessageSource source{ [&](std::string& outgoing_message)
        {
            if (completed) return public_api::WebsocketMessageSourceResult::kDone;
            if (!pending_message) return public_api::WebsocketMessageSourceResult::kWait;
            outgoing_message = std::move(*pending_message);
            pending_message.reset();
            return public_api::WebsocketMessageSourceResult::kMessage;
        } };
        const public_api::WebsocketMessageHandler message_handler{ [&](const public_api::WebsocketMessage& message)
        {
            if (message.binary) return handler(message);
            nlohmann::json event = hermit::internal::ParseJsonWithUniqueKeys(message.data);
            if (!event.is_object() || !event.contains("msg") || !event.at("msg").is_string())
                throw std::invalid_argument{ "Gradio WebSocket event must contain a string msg" };
            const std::string& message_type{ event.at("msg").get_ref<const std::string&>() };
            if (message_type == "send_hash") pending_message = hash_message;
            else if (message_type == "send_data") pending_message = request_message;
            else if (message_type == "queue_full") throw std::runtime_error{ "Gradio queue is full" };
            else if (message_type == "unexpected_error" || message_type == "Server stopped unexpectedly.")
                throw std::runtime_error{ event.value("error", message_type) };
            else if (message_type == "process_completed")
            {
                if (!event.contains("output") || !event.at("output").is_object()
                    || !event.at("output").contains("data") || !event.at("output").at("data").is_array())
                {
                    throw std::invalid_argument{ "Gradio process_completed event must contain output.data array" };
                }
                if (event.contains("success") && event.at("success").is_boolean() && !event.at("success").get<bool>())
                    throw std::runtime_error{ event.value("error", "Gradio prediction failed") };
                if (!cfg.stable_diffusion.api_gradio_output_dir.empty()) deserialize_outputs(event.at("output").at("data"));
                completed = true;
            }
            if (completed && !cfg.stable_diffusion.api_gradio_output_dir.empty())
            {
                if (!handler({ event.dump(), false })) return false;
            }
            else if (!handler(message)) return false;
            return !completed;
        } };
        websocket_executor(request, source, message_handler);
        if (!completed) throw std::runtime_error{ "Gradio WebSocket closed before process_completed" };
    }

} // namespace hermit::sd
