#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "stream_buffer_internal.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    namespace llm
    {
        namespace
        {
            void ApplyCohereModelOverride(const Config& cfg, nlohmann::json& body)
            {
                if (body.is_object() && !cfg.llm.model.empty()) body["model"] = cfg.llm.model;
            }
        }
        std::string StreamVllmCohereChat(const Config& cfg, const public_api::HttpStreamExecutor& stream_executor,
            const public_api::HttpStreamHandler& handler)
        {
            nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            ApplyCohereModelOverride(cfg, body);
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty() || !body.contains("messages")
                || !body.at("messages").is_array() || body.at("messages").empty()
                || !body.contains("stream") || !body.at("stream").is_boolean() || !body.at("stream").get<bool>()
                || (body.contains("max_tokens") && (!body.at("max_tokens").is_number_integer() || body.at("max_tokens") < 0))
                || (body.contains("temperature") && !body.at("temperature").is_number())
                || (body.contains("stop_sequences") && (!body.at("stop_sequences").is_array()
                    || std::any_of(body.at("stop_sequences").begin(), body.at("stop_sequences").end(),
                        [](const nlohmann::json& item) { return !item.is_string(); }))))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Cohere chat streaming requires a model, non-empty messages, and stream:true" });
            }
            for (const nlohmann::json& message : body.at("messages"))
            {
                if (!message.is_object() || !message.contains("role") || !message.at("role").is_string())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Cohere chat messages must be objects with string roles" });
                const std::string& role{ message.at("role").get_ref<const std::string&>() };
                std::string lower_role{ role };
                std::transform(lower_role.begin(), lower_role.end(), lower_role.begin(), [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                });
                if (role != "user" && role != "assistant" && role != "system" && role != "tool" && lower_role != "developer")
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Cohere chat message roles must be user, assistant, system, tool, or developer" });
            }

            bool saw_start{};
            bool saw_end{};
            std::string event_buffer;
            std::size_t scanned{};
            const auto consume_event = [&saw_start, &saw_end](std::string_view event)
            {
                std::string data;
                std::size_t start{};
                while (start <= event.size())
                {
                    const std::size_t end{ event.find('\n', start) };
                    std::string_view line{ event.substr(start, (end == std::string_view::npos ? event.size() : end) - start) };
                    if (line.ends_with('\r')) line.remove_suffix(1);
                    if (line.starts_with("data:"))
                    {
                        line.remove_prefix(5);
                        if (line.starts_with(' ')) line.remove_prefix(1);
                        if (!data.empty()) data.push_back('\n');
                        data.append(line);
                    }
                    if (end == std::string_view::npos) break;
                    start = end + 1;
                }
                if (data.empty()) return;
                const nlohmann::json value = internal::ParseStreamJson(data);
                static constexpr auto event_types{ std::to_array<std::string_view>({
                    "message-start", "content-start", "content-delta", "content-end", "tool-plan-delta",
                    "tool-call-start", "tool-call-delta", "tool-call-end", "citation-start", "citation-end", "debug", "message-end" }) };
                if (!value.is_object() || !value.contains("type") || !value.at("type").is_string()
                    || std::ranges::find(event_types, value.at("type").get_ref<const std::string&>()) == event_types.end())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Cohere chat stream contains an unsupported event type or malformed event" });
                const std::string& type{ value.at("type").get_ref<const std::string&>() };
                if (type == "message-start")
                {
                    if (saw_start || saw_end || !value.contains("id") || !value.at("id").is_string()
                        || value.at("id").get_ref<const std::string&>().empty())
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM Cohere chat stream requires one initial message-start event with a non-empty id" });
                    saw_start = true;
                }
                else if (!saw_start || saw_end)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Cohere chat stream events must follow message-start and precede message-end" });
                }
                if (type == "message-end") saw_end = true;
            };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/cohere/v2/chat", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpStreamHandler validating_handler{ [&event_buffer, &scanned, &consume_event, &handler](std::string_view chunk)
            {
                internal::FeedStreamChunks(event_buffer, chunk, [&](std::size_t)
                {
                    internal::ConsumeStreamFrames(event_buffer, scanned, [&](std::string_view frame)
                    {
                        consume_event(frame);
                    }, true);
                    return true;
                });
                return handler(chunk);
            } };
            const public_api::HttpStreamResponseData response{ stream_executor(request, validating_handler) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
            if (response.stopped_by_handler) return {};
            std::string content_type{ response.content_type.substr(0, response.content_type.find(';')) };
            std::transform(content_type.begin(), content_type.end(), content_type.begin(), [](unsigned char character)
            {
                return static_cast<char>(std::tolower(character));
            });
            if (content_type != "text/event-stream" || !event_buffer.empty() || !saw_start || !saw_end)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Cohere chat stream requires text/event-stream and a complete message-start/message-end event sequence" });
            return {};
        }

        std::string CreateVllmCohereChat(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            ApplyCohereModelOverride(cfg, body);
            const auto has_invalid_message = [](const nlohmann::json& message)
            {
                if (!message.is_object() || !message.contains("role") || !message.at("role").is_string()) return true;
                const std::string& role{ message.at("role").get_ref<const std::string&>() };
                std::string lower_role{ role };
                std::transform(lower_role.begin(), lower_role.end(), lower_role.begin(), [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                });
                return role != "user" && role != "assistant" && role != "system" && role != "tool" && lower_role != "developer";
            };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty() || !body.contains("messages")
                || !body.at("messages").is_array() || body.at("messages").empty()
                || std::any_of(body.at("messages").begin(), body.at("messages").end(), has_invalid_message)
                || (body.contains("stream") && (!body.at("stream").is_boolean() || body.at("stream").get<bool>()))
                || (body.contains("max_tokens") && (!body.at("max_tokens").is_number_integer() || body.at("max_tokens") < 0))
                || (body.contains("temperature") && !body.at("temperature").is_number())
                || (body.contains("stop_sequences") && (!body.at("stop_sequences").is_array()
                    || std::any_of(body.at("stop_sequences").begin(), body.at("stop_sequences").end(),
                        [](const nlohmann::json& item) { return !item.is_string(); }))))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Cohere chat requires a model and non-empty messages with valid roles; stream must be false for typed JSON output, and max_tokens, temperature, and stop_sequences must match Cohere Chat v2 types" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/cohere/v2/chat", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("id") || !response_json.at("id").is_string()
                || response_json.at("id").get_ref<const std::string&>().empty() || !response_json.contains("finish_reason")
                || !response_json.at("finish_reason").is_string() || !response_json.contains("message")
                || !response_json.at("message").is_object()
                || (response_json.contains("usage") && !response_json.at("usage").is_object()
                    && !response_json.at("usage").is_null())
                || (response_json.contains("logprobs") && !response_json.at("logprobs").is_array()
                    && !response_json.at("logprobs").is_null()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Cohere chat response must contain a non-empty id, finish_reason, message object, and valid optional usage/logprobs fields" });
            }
            return response.body;
        }

        std::string CreateVllmCohereEmbed(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            if (body.is_object() && !cfg.llm.model.empty()) body["model"] = cfg.llm.model;
            const auto has_non_empty_array = [](const nlohmann::json& value)
            {
                return value.is_array() && !value.empty();
            };
            const bool has_texts{ body.is_object() && body.contains("texts") };
            const bool has_images{ body.is_object() && body.contains("images") };
            const bool has_inputs{ body.is_object() && body.contains("inputs") };
            const int input_field_count{ static_cast<int>(has_texts) + static_cast<int>(has_images) + static_cast<int>(has_inputs) };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty() || input_field_count != 1
                || (has_texts && (!has_non_empty_array(body.at("texts"))
                    || std::any_of(body.at("texts").begin(), body.at("texts").end(), [](const nlohmann::json& item) { return !item.is_string(); })))
                || (has_images && (!has_non_empty_array(body.at("images"))
                    || std::any_of(body.at("images").begin(), body.at("images").end(), [](const nlohmann::json& item) { return !item.is_string(); })))
                || (has_inputs && (!has_non_empty_array(body.at("inputs"))
                    || std::any_of(body.at("inputs").begin(), body.at("inputs").end(), [](const nlohmann::json& item) { return !item.is_object(); })))
                || (body.contains("input_type") && !body.at("input_type").is_string())
                || (body.contains("output_dimension")
                    && (!body.at("output_dimension").is_number_integer() || body.at("output_dimension") <= 0))
                || (body.contains("truncate") && (!body.at("truncate").is_string()
                    || (body.at("truncate") != "END" && body.at("truncate") != "START" && body.at("truncate") != "NONE")))
                || (body.contains("embedding_types") && (!has_non_empty_array(body.at("embedding_types"))
                    || std::any_of(body.at("embedding_types").begin(), body.at("embedding_types").end(), [](const nlohmann::json& item)
                        { return !item.is_string() || (item != "float" && item != "binary" && item != "ubinary" && item != "base64"); }))))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Cohere embed requires model and exactly one non-empty texts/images/inputs array; optional fields must match Cohere Embed v2 types" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v2/embed", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            const std::size_t input_count{ body.at(has_texts ? "texts" : has_images ? "images" : "inputs").size() };
            const nlohmann::json default_types = nlohmann::json::array({ "float" });
            const nlohmann::json& requested_types{ body.contains("embedding_types") ? body.at("embedding_types") : default_types };
            if (!response_json.is_object() || !response_json.contains("id") || !response_json.at("id").is_string()
                || !response_json.contains("embeddings") || !response_json.at("embeddings").is_object()
                || !response_json.contains("meta") || !response_json.at("meta").is_object()
                || std::any_of(requested_types.begin(), requested_types.end(), [&response_json, input_count](const nlohmann::json& type)
                    {
                        const auto& type_name{ type.get_ref<const std::string&>() };
                        if (!response_json.at("embeddings").contains(type_name)) return true;
                        const nlohmann::json& vectors{ response_json.at("embeddings").at(type_name) };
                        if (!vectors.is_array() || vectors.size() != input_count) return true;
                        const bool is_base64{ type == "base64" };
                        const bool requires_integer_values{ type == "binary" || type == "ubinary" };
                        return std::any_of(vectors.begin(), vectors.end(), [is_base64, requires_integer_values](const nlohmann::json& vector)
                            {
                                if (is_base64) return !vector.is_string();
                                return !vector.is_array() || std::any_of(vector.begin(), vector.end(), [requires_integer_values](const nlohmann::json& value)
                                    {
                                        return !value.is_number() || (requires_integer_values && !value.is_number_integer());
                                    });
                            });
                    })
                || (has_texts && (!response_json.contains("texts") || !response_json.at("texts").is_array()
                    || response_json.at("texts").size() != input_count
                    || response_json.at("texts") != body.at("texts"))))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Cohere embed response must contain an id, per-input embedding vectors, and metadata" });
            }
            return response.body;
        }
    } // namespace llm
} // namespace hermit
