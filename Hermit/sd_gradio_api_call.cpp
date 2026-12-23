#include <algorithm>
#include <charconv>
#include <cctype>
#include <filesystem>
#include <iterator>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/url/url.hpp>
#include <nlohmann/json.hpp>

#include "config.hpp"
#include "filesystem.hpp"
#include "json_object_keys_internal.hpp"
#include "path_segment_internal.hpp"
#include "public_http_api.hpp"
#include "sd_gradio_api_internal.hpp"
#include "string_utils.hpp"
#include "stream_buffer_internal.hpp"

namespace hermit::sd::internal
{
    void CallModernGradioApi(const Config& cfg, const public_api::HttpExecutor& http_executor,
        const public_api::HttpStreamExecutor& http_stream_executor,
        const public_api::WebsocketMessageHandler& handler, const filesystem::FileReader& file_reader,
        const public_api::BinaryStorage& binary_storage, nlohmann::json inputs, std::string path_prefix)
    {
        if (!http_stream_executor || cfg.stable_diffusion.api_gradio_api_name.empty()
            || cfg.stable_diffusion.api_gradio_api_name.starts_with('/'))
            throw std::invalid_argument{ "stable-diffusion-api gradio-call requires an unprefixed API name and HTTP stream executor" };
        const std::string encoded_api_name{ EncodeGradioFilePath(cfg.stable_diffusion.api_gradio_api_name) };
        if (!cfg.stable_diffusion.api_gradio_output_dir.empty() && !binary_storage)
            throw std::invalid_argument{ "stable-diffusion-api gradio output directory requires binary storage" };
        if (!cfg.stable_diffusion.api_gradio_files.empty())
        {
            const nlohmann::json files = hermit::internal::ParseJsonWithUniqueKeys(cfg.stable_diffusion.api_gradio_files);
            if (!files.is_object())
                throw std::invalid_argument{ "stable-diffusion-api gradio-call files must be a JSON object" };
            std::set<std::size_t> seen_indexes;
            for (const auto& [input_index_text, file_values] : files.items())
            {
                std::size_t input_index{};
                const auto index_result{ std::from_chars(input_index_text.data(), input_index_text.data() + input_index_text.size(), input_index) };
                if (input_index_text.empty() || index_result.ec != std::errc{}
                    || index_result.ptr != input_index_text.data() + input_index_text.size()
                    || input_index >= inputs.size() || !seen_indexes.insert(input_index).second)
                    throw std::invalid_argument{ "stable-diffusion-api gradio-call file input index is invalid or out of range" };
                if (file_values.is_string())
                {
                    if (file_values.get_ref<const std::string&>().empty())
                        throw std::invalid_argument{ "stable-diffusion-api gradio-call file paths must not be empty" };
                    inputs[input_index] = nlohmann::json{ { "path", file_values } };
                }
                else if (file_values.is_array() && !file_values.empty())
                {
                    nlohmann::json file_array = nlohmann::json::array();
                    for (const auto& path : file_values)
                    {
                        if (!path.is_string() || path.get_ref<const std::string&>().empty())
                            throw std::invalid_argument{ "stable-diffusion-api gradio-call file paths must be non-empty strings" };
                        file_array.push_back(nlohmann::json{ { "path", path } });
                    }
                    inputs[input_index] = std::move(file_array);
                }
                else
                {
                    throw std::invalid_argument{ "stable-diffusion-api gradio-call files must map indexes to paths or non-empty path arrays" };
                }
            }
        }
        const auto to_utf8{ [](const std::u8string& value)
        {
            return std::string{ reinterpret_cast<const char*>(value.data()), value.size() };
        } };
        std::vector<std::filesystem::path> local_file_paths{};
        const auto collect_local_files{ [&](auto&& self, nlohmann::json& value) -> void
        {
            if (value.is_object())
            {
                const auto path_iterator{ value.find("path") };
                if (path_iterator != value.end() && path_iterator->is_string()
                    && !value.contains("url"))
                {
                    const std::string& path_text{ path_iterator->get_ref<const std::string&>() };
                    if (path_text.find("://") == std::string::npos)
                    {
                        if (path_text.empty() || path_text.find('\0') != std::string::npos)
                            throw std::invalid_argument{ "Gradio local file path must be non-empty and contain no NUL" };
                        local_file_paths.push_back(filesystem::StringToPathByConfig(path_text, cfg));
                        return;
                    }
                }
                for (auto iterator{ value.begin() }; iterator != value.end(); ++iterator) self(self, iterator.value());
            }
            else if (value.is_array())
            {
                for (auto& item : value) self(self, item);
            }
        } };
        collect_local_files(collect_local_files, inputs);
        if (!local_file_paths.empty())
        {
            if (!file_reader) throw std::invalid_argument{ "Gradio local file inputs require a file reader" };
            const std::string boundary{ "HermitGradioUpload" + MakeGradioSessionHash({}) };
            std::string multipart_body{};
            for (const std::filesystem::path& path : local_file_paths)
            {
                const std::string original_name{ to_utf8(path.filename().u8string()) };
                if (original_name.empty() || std::any_of(original_name.begin(), original_name.end(), [](unsigned char character)
                    { return character < 0x20 || character == 0x7f; }))
                {
                    throw std::invalid_argument{ "Gradio upload filename is empty or contains control characters" };
                }
            }
            for (const std::filesystem::path& path : local_file_paths)
            {
                const std::string original_name{ to_utf8(path.filename().u8string()) };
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
            }
            multipart_body += "--" + boundary + "--\r\n";
            const std::string upload_prefix{ path_prefix.ends_with("/gradio_api") ? path_prefix : path_prefix + "/gradio_api" };
            const public_api::HttpRequestData upload_request{ BuildGradioApiRequest(cfg, "POST", upload_prefix + "/upload",
                std::move(multipart_body), "multipart/form-data; boundary=" + boundary) };
            const public_api::HttpResponseData upload_response{ http_executor(upload_request) };
            public_api::EnsureSuccess(upload_response);
            const nlohmann::json uploaded_paths = hermit::internal::ParseJsonWithUniqueKeys(upload_response.body);
            if (!uploaded_paths.is_array() || uploaded_paths.size() != local_file_paths.size()
                || std::any_of(uploaded_paths.begin(), uploaded_paths.end(), [](const nlohmann::json& value)
                    { return !IsValidGradioUploadedPath(value); }))
            {
                throw std::invalid_argument{ "Gradio upload response must contain one non-empty path per uploaded file" };
            }
            std::size_t uploaded_index{};
            const auto replace_local_files{ [&](auto&& self, nlohmann::json& value) -> void
            {
                if (value.is_object())
                {
                    const auto path_iterator{ value.find("path") };
                    if (path_iterator != value.end() && path_iterator->is_string() && !value.contains("url"))
                    {
                        const std::string& path_text{ path_iterator->get_ref<const std::string&>() };
                        if (path_text.find("://") == std::string::npos)
                        {
                            value["path"] = uploaded_paths.at(uploaded_index++);
                            value["meta"] = { { "_type", "gradio.FileData" } };
                            return;
                        }
                    }
                    for (auto iterator{ value.begin() }; iterator != value.end(); ++iterator) self(self, iterator.value());
                }
                else if (value.is_array())
                {
                    for (auto& item : value) self(self, item);
                }
            } };
            replace_local_files(replace_local_files, inputs);
            if (uploaded_index != uploaded_paths.size())
                throw std::invalid_argument{ "Gradio local file input upload mapping is inconsistent" };
        }
        nlohmann::json request_body{ { "data", inputs } };
        if (!cfg.stable_diffusion.api_gradio_session_hash.empty())
            request_body["session_hash"] = MakeGradioSessionHash(cfg.stable_diffusion.api_gradio_session_hash);
        const std::string call_path{ path_prefix + "/call/" + encoded_api_name };
        const public_api::HttpResponseData submitted{ http_executor(BuildGradioApiRequest(cfg, "POST", call_path,
            request_body.dump(), "application/json")) };
        public_api::EnsureSuccess(submitted);
        const nlohmann::json submission = hermit::internal::ParseJsonWithUniqueKeys(submitted.body);
        if (!submission.is_object() || !submission.contains("event_id") || !submission.at("event_id").is_string()
            || submission.at("event_id").get_ref<const std::string&>().empty())
            throw std::invalid_argument{ "Gradio call response must contain a non-empty event_id" };
        const std::string& event_id{ submission.at("event_id").get_ref<const std::string&>() };
        if (!hermit::internal::IsSafeIdentifierSegment(event_id))
            throw std::invalid_argument{ "Gradio call response contains an unsafe event_id" };
        boost::urls::url event_segment;
        event_segment.set_path("/");
        event_segment.segments().push_back(event_id);
        const std::string encoded_event_id{ event_segment.encoded_path().substr(1) };
        const public_api::HttpRequestData result_request{ BuildGradioApiRequest(cfg, "GET", call_path + "/" + encoded_event_id, {}, {}) };
        const auto save_modern_file_outputs{ [&](nlohmann::json& output_data)
        {
            if (cfg.stable_diffusion.api_gradio_output_dir.empty()) return;
            if (!binary_storage) throw std::invalid_argument{ "stable-diffusion-api gradio output directory requires binary storage" };
            std::size_t output_index{};
            const auto save_files{ [&](auto&& self, nlohmann::json& value, bool validate_only) -> void
            {
                if (value.is_array())
                {
                    for (auto& item : value) self(self, item, validate_only);
                    return;
                }
                if (!value.is_object()) return;
                const auto meta{ value.find("meta") };
                if (meta != value.end() && meta->is_object() && meta->value("_type", std::string{}) == "gradio.FileData")
                {
                    if (!value.contains("path") || !value.at("path").is_string()
                        || !value.contains("url") || !value.at("url").is_string())
                        throw std::invalid_argument{ "Modern Gradio FileData output must contain path and url strings" };
                    std::string server_path{ value.at("path").get_ref<const std::string&>() };
                    std::string file_url{ value.at("url").get_ref<const std::string&>() };
                    // Windows Gradio may return native separators in both fields.
                    // Normalize drive-rooted paths before validating the route.
                    if (server_path.size() >= 3 && std::isalpha(static_cast<unsigned char>(server_path[0]))
                        && server_path[1] == ':' && (server_path[2] == '\\' || server_path[2] == '/'))
                    {
                        std::replace(server_path.begin(), server_path.end(), '\\', '/');
                        std::replace(file_url.begin(), file_url.end(), '\\', '/');
                    }
                    std::string_view file_url_path{ file_url };
                    if (file_url_path.starts_with("https://") || file_url_path.starts_with("http://"))
                    {
                        const std::size_t authority_end{ file_url_path.find('/', file_url_path.find("://") + 3) };
                        if (authority_end == std::string_view::npos)
                            throw std::invalid_argument{ "Modern Gradio FileData URL must contain a file route" };
                        file_url_path.remove_prefix(authority_end);
                    }
                    const std::string standard_route{ (path_prefix.ends_with("/gradio_api")
                        ? path_prefix : path_prefix + "/gradio_api") + "/file=" };
                    const std::string short_route{ path_prefix + "/file=" };
                    const bool is_known_route{ file_url_path.starts_with(standard_route) || file_url_path.starts_with(short_route)
                        || file_url_path.starts_with("/c/file=") };
                    if (server_path.empty() || !is_known_route || file_url_path.find_first_of("?#\\\\") != std::string_view::npos)
                        throw std::invalid_argument{ "Modern Gradio FileData output must use a recognized Gradio file URL" };
                    const std::string_view route_prefix{ file_url_path.substr(0, file_url_path.find("file=") + 5) };
                    const std::string target{ std::string{ route_prefix } + EncodeGradioFilePath(server_path) };
                    if (validate_only) return;
                    const public_api::HttpRequestData file_request{ BuildGradioApiRequest(cfg, "GET", target, {}, {}) };
                    const public_api::HttpResponseData file_response{ http_executor(file_request) };
                    public_api::EnsureSuccess(file_response);
                    std::string extension{ "bin" };
                    if (value.contains("orig_name") && value.at("orig_name").is_string())
                    {
                        const std::string& name{ value.at("orig_name").get_ref<const std::string&>() };
                        const std::size_t dot{ name.find_last_of('.') };
                        if (dot != std::string::npos && dot + 1 < name.size())
                        {
                            const std::string_view candidate{ name.data() + dot + 1, name.size() - dot - 1 };
                            if (candidate.size() <= 10 && std::all_of(candidate.begin(), candidate.end(), [](unsigned char character)
                                { return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                                    || (character >= '0' && character <= '9'); }))
                                extension = candidate;
                        }
                    }
                    const std::string relative_path{ cfg.stable_diffusion.api_gradio_output_dir + "/gradio-output-"
                        + std::to_string(output_index++) + "." + extension };
                    binary_storage(relative_path, file_response.body);
                    value = relative_path;
                    return;
                }
                for (auto iterator{ value.begin() }; iterator != value.end(); ++iterator) self(self, iterator.value(), validate_only);
            } };
            // Validate every reference before fetching or writing any output.
            save_files(save_files, output_data, true);
            save_files(save_files, output_data, false);
        } };
        std::string line_buffer;
        std::size_t scanned{};
        std::string event_name;
        std::string event_data;
        std::optional<nlohmann::json> final_data;
        const auto dispatch_event{ [&]
        {
            if (event_name.empty() && event_data.empty()) return;
            if (final_data) throw std::invalid_argument{ "Gradio SSE stream contained events after completion" };
            if (event_name == "heartbeat")
            {
                if (!event_data.empty() && event_data != "null")
                    throw std::invalid_argument{ "Gradio heartbeat event must not contain data" };
            }
            else if (event_name == "error")
                throw std::runtime_error{ event_data.empty() ? "Gradio call failed" : event_data };
            else if (event_name == "generating" || event_name == "complete")
            {
                nlohmann::json data = hermit::internal::ParseJsonWithUniqueKeys(event_data);
                if (!data.is_array()) throw std::invalid_argument{ "Gradio SSE event data must be a JSON array" };
                if (event_name == "complete")
                {
                    final_data = std::move(data);
                }
            }
            else throw std::invalid_argument{ "Gradio SSE stream contained an unsupported event type" };
            event_name.clear();
            event_data.clear();
        } };
        const public_api::HttpStreamHandler sse_handler{ [&](std::string_view chunk)
        {
            return llm::internal::FeedStreamLines(line_buffer, chunk, [&]
            {
                return llm::internal::ConsumeStreamLines(line_buffer, scanned, [&](std::string_view line)
                    {
                    line.remove_suffix(1);
                    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
                    if (line.empty()) dispatch_event();
                    else if (line.front() != ':')
                    {
                        const std::size_t separator{ line.find(':') };
                        const std::string_view field{ line.data(), separator == std::string::npos ? line.size() : separator };
                        std::string_view value{ separator == std::string::npos ? std::string_view{} : std::string_view{ line }.substr(separator + 1) };
                        if (!value.empty() && value.front() == ' ') value.remove_prefix(1);
                        if (field == "event") event_name.assign(value);
                        else if (field == "data")
                        {
                            if (!event_data.empty()) llm::internal::AppendStreamEvent(event_data, "\n");
                            llm::internal::AppendStreamEvent(event_data, value);
                        }
                    }
                    return true;
                });
            });
        } };
        const public_api::HttpStreamResponseData streamed{ http_stream_executor(result_request, sse_handler) };
        if (streamed.status_code < 200 || streamed.status_code >= 300)
            throw std::runtime_error{ "Gradio result stream returned HTTP status " + std::to_string(streamed.status_code) };
        std::string stream_content_type{ streamed.content_type };
        std::transform(stream_content_type.begin(), stream_content_type.end(), stream_content_type.begin(), [](unsigned char character)
        {
            return static_cast<char>(std::tolower(character));
        });
        if (!stream_content_type.starts_with("text/event-stream"))
            throw std::invalid_argument{ "Gradio call result must use text/event-stream content type" };
        if (!line_buffer.empty())
        {
            std::string trailing_line{ std::move(line_buffer) };
            line_buffer.clear();
            trailing_line.push_back('\n');
            if (!sse_handler(trailing_line)) throw std::runtime_error{ "Gradio SSE result handler stopped before completion" };
        }
        dispatch_event();
        if (!final_data) throw std::runtime_error{ "Gradio SSE stream ended without a complete event" };
        // A complete event can still be followed by an invalid event or transport failure.
        save_modern_file_outputs(*final_data);
        if (!handler({ final_data->dump(), false })) return;
        return;
    }
}
