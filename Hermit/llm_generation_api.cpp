#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "generation_json_internal.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"
#include "stream_buffer_internal.hpp"

namespace hermit
{
    namespace llm
    {
        using internal::IsJsonResponseContentType;

        std::string PredictLlamaCppVertexAi(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor&, const public_api::HttpStreamHandler&)
        {
            const auto reject_request{ [](std::string description) -> void
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ std::move(description) });
            } };
            if (cfg.llm.backend_name != "llama-cpp" || cfg.llm.api_method != "POST"
                || cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty()
                || !IsJsonResponseContentType(cfg.llm.api_content_type))
            {
                reject_request("llama.cpp Vertex AI predict requires POST, --request-json, and no body file");
            }

            const nlohmann::json request_json = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!request_json.is_object())
                reject_request("llama.cpp Vertex AI predict request must be a JSON object");

            if (!request_json.contains("instances") || !request_json.at("instances").is_array()
                || request_json.at("instances").empty() || request_json.at("instances").size() > 128)
            {
                reject_request("llama.cpp Vertex AI instances must be an array of 1 to 128 objects");
            }
            const auto validate_instance{ [&](const nlohmann::json& instance)
            {
                if (!instance.is_object()) reject_request("llama.cpp Vertex AI instances must contain JSON objects");
                if (!instance.contains("@requestFormat") || !instance.at("@requestFormat").is_string()
                    || instance.at("@requestFormat").get_ref<const std::string&>().empty())
                {
                    reject_request("llama.cpp Vertex AI instances require a non-empty string @requestFormat");
                }
                if (instance.contains("stream") && (!instance.at("stream").is_boolean() || instance.at("stream") == true))
                    reject_request("llama.cpp Vertex AI prediction does not support streaming");
            } };
            for (const nlohmann::json& instance : request_json.at("instances")) validate_instance(instance);

            const public_api::HttpResponseData response{ MakeApiRequest(cfg, executor) };
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("predictions")
                || !response_json.at("predictions").is_array()
                || response_json.at("predictions").size() != request_json.at("instances").size())
            {
                reject_request("llama.cpp Vertex AI predict response must contain one prediction per instance");
            }
            return response.body;
        }

        static std::string ExecuteLlamaCppCompletionTask(const Config& cfg, const nlohmann::json& body,
            std::string_view target, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump(), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            if (!cfg.llama_cpp.conversation_id.empty())
            {
                if (!body.value("stream", false)
                    || std::any_of(cfg.llama_cpp.conversation_id.begin(), cfg.llama_cpp.conversation_id.end(),
                        [](unsigned char character) { return character < 0x20 || character == 0x7f; }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp resumable completion requires stream:true and a conversation ID without control characters" });
                }
                request.headers.emplace("X-Conversation-Id", cfg.llama_cpp.conversation_id);
            }

            if (body.value("stream", false))
            {
                if (!stream_executor || !handler)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp streaming completion requires stream executor and handler" });
                }
                const public_api::HttpStreamResponseData response{ stream_executor(request, handler) };
                public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
                if (!internal::IsEventStreamContentType(response.content_type))
                {
                    hermit::ThrowBackendResponse("llama.cpp streaming completion response must use text/event-stream");
                }
                return {};
            }

            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            const auto is_completion_record{ [](const nlohmann::json& completion)
            {
                return completion.is_object() && (!completion.contains("content") || completion.at("content").is_string())
                    && (!completion.contains("tokens") || completion.at("tokens").is_array())
                    && (!completion.contains("stop") || completion.at("stop").is_boolean());
            } };
            if ((!response_json.is_object() && !response_json.is_array())
                || (response_json.is_object() && !is_completion_record(response_json))
                || (response_json.is_array() && !std::all_of(response_json.begin(), response_json.end(), is_completion_record)))
            {
                hermit::ThrowBackendResponse("llama.cpp native completion response must be an object or array of completion records");
            }
            return response.body;
        }

        std::string CreateLlamaCppCompletion(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("prompt")
                || (!body.at("prompt").is_string() && !body.at("prompt").is_array() && !body.at("prompt").is_object())
                || (body.contains("stream") && !body.at("stream").is_boolean()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp native completion options must be an object with a string, array, or object prompt and optional boolean stream" });
            }
            const std::string_view target{ cfg.llm.api_path == "/completions" ? "/completions" : "/completion" };
            return ExecuteLlamaCppCompletionTask(cfg, body, target, executor, stream_executor, handler);
        }

        std::string CreateLlamaCppInfill(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            const bool valid_context{ body.is_object() && body.contains("input_prefix") && body.at("input_prefix").is_string()
                && body.contains("input_suffix") && body.at("input_suffix").is_string()
                && (!body.contains("prompt") || body.at("prompt").is_string())
                && (!body.contains("input_extra") || (body.at("input_extra").is_array()
                    && std::all_of(body.at("input_extra").begin(), body.at("input_extra").end(), [](const nlohmann::json& chunk)
                    {
                        return chunk.is_object() && chunk.contains("text") && chunk.at("text").is_string()
                            && (!chunk.contains("filename") || chunk.at("filename").is_string());
                    }))) };
            if (!valid_context || (body.contains("stream") && !body.at("stream").is_boolean()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp infill options must contain string input_prefix and input_suffix, optional string prompt, optional input_extra records with string text and filename, and optional boolean stream" });
            }
            return ExecuteLlamaCppCompletionTask(cfg, body, "/infill", executor, stream_executor, handler);
        }

        std::string ControlLlamaCppChatCompletion(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("id") || !body.at("id").is_string()
                || body.at("id").get_ref<const std::string&>().empty()
                || !body.contains("action") || !body.at("action").is_string() || body.at("action") != "reasoning_end"
                || (body.contains("model") && !body.at("model").is_string()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp chat control requires a non-empty string id, action reasoning_end, and optional string model" });
            }
            if (!cfg.llm.model.empty()) body["model"] = cfg.llm.model;

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/chat/completions/control", body.dump(), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_body = internal::ParseResponseJson(response.body);
            if (!response_body.is_object() || !response_body.contains("success") || !response_body.at("success").is_boolean()
                || (response_body.contains("message") && !response_body.at("message").is_string()))
            {
                hermit::ThrowBackendResponse("llama.cpp chat control response must contain boolean success and optional string message");
            }
            return response.body;
        }

        static public_api::HttpRequestData MakeLlamaCppStreamRequest(const Config& cfg, std::string_view target,
            public_api::HttpMethod method, std::string body = {})
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, std::move(body), std::move(options)) };
            request.method = method;
            if (method == public_api::HttpMethod::kPost) request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            return request;
        }

        static void ValidateLlamaCppTaskEvent(std::string_view frame, const std::unordered_set<std::string>& conversations,
            bool& received_snapshot)
        {
            std::string data;
            while (!frame.empty())
            {
                const auto end{ frame.find('\n') };
                auto line{ frame.substr(0, end) };
                if (line.ends_with('\r')) line.remove_suffix(1);
                if (line.starts_with("data:"))
                {
                    line.remove_prefix(5);
                    if (line.starts_with(' ')) line.remove_prefix(1);
                    if (!data.empty()) data += '\n';
                    data.append(line);
                }
                if (end == std::string_view::npos) break;
                frame.remove_prefix(end + 1);
            }
            if (data.empty()) return;
            const auto invalid{ [] { hermit::ThrowBackendResponse("Invalid llama.cpp task event"); } };
            const nlohmann::json event = internal::ParseResponseJson(data);
            if (!event.is_object() || !event.contains("event") || !event.at("event").is_string()) { invalid(); return; }
            const auto& kind{ event.at("event").get_ref<const std::string&>() };
            const auto valid_task{ [&](const nlohmann::json& task)
            {
                return task.is_object() && task.contains("id") && task.at("id").is_number_integer()
                    && task.at("id").get<std::int64_t>() > 0 && task.contains("conv_id") && task.at("conv_id").is_string()
                    && conversations.contains(task.at("conv_id").get<std::string>())
                    && task.contains("status") && task.at("status").is_string()
                    && task.contains("offset") && task.at("offset").is_number_unsigned();
            } };
            if (kind == "snapshot")
            {
                if (received_snapshot || !event.contains("tasks") || !event.at("tasks").is_array()
                    || !std::all_of(event.at("tasks").begin(), event.at("tasks").end(), valid_task)) invalid();
                received_snapshot = true;
            }
            else if (kind == "task_started" || kind == "task_exited")
            {
                if (!received_snapshot || !event.contains("conv_id") || !event.at("conv_id").is_string()
                    || !conversations.contains(event.at("conv_id").get<std::string>())
                    || !event.contains("task") || !valid_task(event.at("task"))
                    || event.at("task").at("conv_id") != event.at("conv_id")) invalid();
            }
            else if (kind == "task_output")
            {
                if (!received_snapshot || !event.contains("conv_id") || !event.at("conv_id").is_string()
                    || !conversations.contains(event.at("conv_id").get<std::string>())
                    || !event.contains("id") || !event.at("id").is_number_integer()
                    || event.at("id").get<std::int64_t>() <= 0
                    || !event.contains("offset") || !event.at("offset").is_number_unsigned()) invalid();
            }
            else invalid();
        }

        public_api::HttpStreamResponseData StreamLlamaCppTaskEvents(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json options = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!executor || !handler || !options.is_object() || options.size() != 1
                || !options.contains("conversation_ids") || !options.at("conversation_ids").is_array()
                || options.at("conversation_ids").empty() || !std::all_of(options.at("conversation_ids").begin(),
                    options.at("conversation_ids").end(), [](const nlohmann::json& id)
                    { return id.is_string() && !id.get_ref<const std::string&>().empty()
                        && id.get_ref<const std::string&>().find(',') == std::string::npos; }))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp task events requires nonempty conversation IDs without commas and a stream handler" });
            std::string ids;
            std::unordered_set<std::string> conversations;
            for (const auto& id : options.at("conversation_ids"))
            {
                if (!ids.empty()) ids += ',';
                ids += id.get<std::string>();
                const auto& value{ id.get_ref<const std::string&>() };
                conversations.insert(value.substr(0, value.find("::")));
            }
            boost::urls::url target{ "/tools/tasks/events" };
            target.params().set("conv_ids", ids);
            const auto request{ MakeLlamaCppStreamRequest(cfg, target.encoded_target(), public_api::HttpMethod::kGet) };
            std::string pending;
            std::size_t scanned{};
            bool received_snapshot{};
            const public_api::HttpStreamHandler checked{ [&](std::string_view chunk)
            {
                internal::FeedStreamChunks(pending, chunk, [&](std::size_t previous)
                {
                    internal::NormalizeAppendedStreamLineEndings(pending, previous, &scanned);
                    internal::ConsumeStreamFrames(pending, scanned, [&](std::string_view frame)
                        { ValidateLlamaCppTaskEvent(frame, conversations, received_snapshot); });
                    return true;
                });
                return handler(chunk);
            } };
            const auto response{ executor(request, checked) };
            if (!response.stopped_by_handler && (!pending.empty() || !received_snapshot))
                hermit::ThrowBackendResponse("Incomplete llama.cpp task event");
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
            if (!internal::IsEventStreamContentType(response.content_type))
                hermit::ThrowBackendResponse("llama.cpp task events response must use text/event-stream");
            return response;
        }

        public_api::HttpStreamResponseData ResumeLlamaCppStream(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler)
        {
            if (!executor || !handler || cfg.llama_cpp.conversation_id.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp stream resume requires a conversation ID, stream executor, and handler" });
            }
            boost::urls::url target{ "/v1/stream" };
            target.params().set("conv_id", cfg.llama_cpp.conversation_id);
            target.params().set("from", std::to_string(cfg.llama_cpp.stream_offset));
            const public_api::HttpRequestData request{ MakeLlamaCppStreamRequest(cfg, target.encoded_target(),
                public_api::HttpMethod::kGet) };
            const public_api::HttpStreamResponseData response{ executor(request, handler) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
            if (!internal::IsEventStreamContentType(response.content_type))
            {
                hermit::ThrowBackendResponse("llama.cpp resumed stream response must use text/event-stream");
            }
            return response;
        }

        std::string LookupLlamaCppStreams(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json options = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!options.is_object() || options.size() != 1 || !options.contains("conversation_ids") || !options.at("conversation_ids").is_array()
                || !std::all_of(options.at("conversation_ids").begin(), options.at("conversation_ids").end(),
                    [](const nlohmann::json& id) { return id.is_string() && !id.get_ref<const std::string&>().empty(); }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp stream lookup options require a conversation_ids array of non-empty strings" });
            }
            const public_api::HttpRequestData request{ MakeLlamaCppStreamRequest(cfg, "/v1/streams/lookup",
                public_api::HttpMethod::kPost, options.dump()) };
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_body = internal::ParseResponseJson(response.body);
            const auto requested{ options.at("conversation_ids").get<std::vector<std::string>>() };
            if (!response_body.is_array() || !std::all_of(response_body.begin(), response_body.end(), [&](const nlohmann::json& session)
                {
                    return session.is_object() && session.contains("conversation_id") && session.at("conversation_id").is_string()
                        && std::any_of(requested.begin(), requested.end(), [&](const std::string& id)
                            { const auto& actual{ session.at("conversation_id").get_ref<const std::string&>() };
                              return actual == id || actual.starts_with(id + "::"); })
                        && session.contains("is_done") && session.at("is_done").is_boolean()
                        && session.contains("total_bytes") && session.at("total_bytes").is_number_unsigned()
                        && session.contains("started_at") && session.at("started_at").is_number_integer()
                        && session.contains("completed_at") && session.at("completed_at").is_number_integer();
                }))
            {
                hermit::ThrowBackendResponse("llama.cpp stream lookup response must be an array of session records");
            }
            return response.body;
        }

        void CancelLlamaCppStream(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llama_cpp.conversation_id.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp stream cancellation requires a conversation ID" });
            }
            boost::urls::url target{ "/v1/stream" };
            target.params().set("conv_id", cfg.llama_cpp.conversation_id);
            const public_api::HttpRequestData request{ MakeLlamaCppStreamRequest(cfg, target.encoded_target(),
                public_api::HttpMethod::kDelete) };
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (response.status_code != 204 || !response.body.empty())
            {
                hermit::ThrowBackendResponse("llama.cpp stream cancellation must return an empty 204 response");
            }
        }

        public_api::HttpStreamResponseData StreamKcGeneration(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("prompt") || !body.at("prompt").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--request-json must be a KoboldCpp generation object containing a string prompt" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/api/extra/generate/stream", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            if (!executor || !handler) throw std::invalid_argument{ "KoboldCpp stream executor and handler are required" };
            const public_api::HttpStreamResponseData response{ executor(request, handler) };
            if (response.status_code < 200 || response.status_code >= 300)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp generation stream returned HTTP status " + std::to_string(response.status_code) });
            }
            return response;
        }

        std::string ManageKcGeneration(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const std::string& action{ cfg.kc.generation_action };
            const bool has_body{ !cfg.llm.api_options.empty() };
            nlohmann::json body = nlohmann::json::object();
            if (has_body)
            {
                body = internal::ParseGenerationJson(cfg.llm.api_options);
                if (!body.is_object() || (body.contains("genkey") && (!body.at("genkey").is_string() || body.at("genkey").get_ref<const std::string&>().empty())))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "--request-json must be an object with an optional non-empty string genkey" });
                }
            }
            if ((action == "check" || action == "logprobs") && has_body && !body.contains("genkey"))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "generation check POST requires genkey" });
            }
            if (action != "check" && action != "abort" && action != "logprobs")
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Unsupported KoboldCpp generation action" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
                action == "check" ? "/api/extra/generate/check" : action == "abort" ? "/api/extra/abort" : "/api/extra/last_logprobs",
                has_body ? body.dump() : std::string{}, std::move(options)) };
            request.method = (action == "check" || action == "logprobs") && !has_body
                ? public_api::HttpMethod::kGet : public_api::HttpMethod::kPost;
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (action == "abort")
            {
                const nlohmann::json response_json = internal::ParseResponseJson(response.body);
                const auto is_boolean_string = [](const nlohmann::json& value)
                {
                    return value.is_string() && (value == "true" || value == "false");
                };
                if (!response_json.is_object() || !response_json.contains("success") || !is_boolean_string(response_json.at("success"))
                    || !response_json.contains("done") || !is_boolean_string(response_json.at("done")))
                {
                    hermit::ThrowBackendResponse("KoboldCpp abort response must contain string success and done fields set to true or false");
                }
            }
            else if (action == "logprobs")
            {
                const nlohmann::json response_json = internal::ParseResponseJson(response.body);
                if (!response_json.is_object() || (response_json.contains("logprobs")
                    && !response_json.at("logprobs").is_null() && !response_json.at("logprobs").is_object()))
                {
                    hermit::ThrowBackendResponse("KoboldCpp last_logprobs response must be an object with an optional nullable logprobs object");
                }
            }
            return response.body;
        }
    } // namespace llm
} // namespace hermit
