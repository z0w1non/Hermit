#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    namespace llm
    {
        using internal::IsJsonResponseContentType;

        std::string PredictLlamaCppVertexAi(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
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

            const nlohmann::json request_json = nlohmann::json::parse(cfg.llm.api_options);
            if (!request_json.is_object())
                reject_request("llama.cpp Vertex AI predict request must be a JSON object");

            const bool has_instances{ request_json.contains("instances") };
            std::size_t instance_count{};
            bool is_streaming{};
            const auto validate_instance{ [&](const nlohmann::json& instance, bool require_format)
            {
                if (!instance.is_object()) reject_request("llama.cpp Vertex AI instances must contain JSON objects");
                if (require_format && (!instance.contains("@requestFormat") || !instance.at("@requestFormat").is_string()
                    || instance.at("@requestFormat").get_ref<const std::string&>().empty()))
                {
                    reject_request("llama.cpp Vertex AI instances require a non-empty string @requestFormat");
                }
                if (instance.contains("@requestFormat")
                    && (!instance.at("@requestFormat").is_string() || instance.at("@requestFormat").get_ref<const std::string&>().empty()))
                {
                    reject_request("llama.cpp Vertex AI @requestFormat must be a non-empty string");
                }
                if (instance.contains("stream") && !instance.at("stream").is_boolean())
                    reject_request("llama.cpp Vertex AI stream must be a boolean");
                is_streaming = is_streaming || instance.value("stream", false);
            } };

            if (has_instances)
            {
                if (!request_json.at("instances").is_array() || request_json.at("instances").empty())
                    reject_request("llama.cpp Vertex AI instances must be a non-empty array");
                instance_count = request_json.at("instances").size();
                for (const nlohmann::json& instance : request_json.at("instances")) validate_instance(instance, true);
                if (instance_count > 1 && is_streaming)
                    reject_request("llama.cpp Vertex AI streaming supports only one instance");
            }
            else
            {
                validate_instance(request_json, false);
                instance_count = 1;
            }

            if (is_streaming)
            {
                if (!stream_executor || !handler)
                    reject_request("llama.cpp Vertex AI streaming requires stream executor and handler");
                const public_api::HttpStreamResponseData response{ StreamApiRequest(cfg, stream_executor, handler) };
                if (response.content_type.find("text/event-stream") == std::string::npos)
                    reject_request("llama.cpp Vertex AI streaming response must use text/event-stream");
                return {};
            }

            const public_api::HttpResponseData response{ MakeApiRequest(cfg, executor) };
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (has_instances && (!response_json.is_object() || !response_json.contains("predictions")
                || !response_json.at("predictions").is_array() || response_json.at("predictions").size() != instance_count))
            {
                reject_request("llama.cpp Vertex AI predict response must contain one prediction per instance");
            }
            const std::string direct_format{ request_json.value("@requestFormat", "chatCompletions") };
            if (!has_instances && (direct_format == "chatCompletions" || direct_format == "/v1/chat/completions"
                || direct_format == "/chat/completions"))
            {
                if (!response_json.is_object() || !response_json.contains("choices") || !response_json.at("choices").is_array())
                    reject_request("llama.cpp Vertex AI direct chat response must contain a choices array");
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
                public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
                std::string normalized_content_type{ response.content_type };
                std::transform(normalized_content_type.begin(), normalized_content_type.end(), normalized_content_type.begin(),
                    [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
                if (!normalized_content_type.starts_with("text/event-stream"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp streaming completion response must use text/event-stream" });
                }
                return {};
            }

            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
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
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp native completion response must be an object or array of completion records" });
            }
            return response.body;
        }

        std::string CreateLlamaCppCompletion(const Config& cfg, const public_api::HttpExecutor& executor,
            const public_api::HttpStreamExecutor& stream_executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
            nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
            const nlohmann::json response_body = nlohmann::json::parse(response.body);
            if (!response_body.is_object() || !response_body.contains("success") || !response_body.at("success").is_boolean()
                || (response_body.contains("message") && !response_body.at("message").is_string()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp chat control response must contain boolean success and optional string message" });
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
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
            std::string normalized_content_type{ response.content_type };
            std::transform(normalized_content_type.begin(), normalized_content_type.end(), normalized_content_type.begin(),
                [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
            if (!normalized_content_type.starts_with("text/event-stream"))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp resumed stream response must use text/event-stream" });
            }
            return response;
        }

        std::string LookupLlamaCppStreams(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json options = nlohmann::json::parse(cfg.llm.api_options);
            if (!options.is_object() || !options.contains("conversation_ids") || !options.at("conversation_ids").is_array()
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
            const nlohmann::json response_body = nlohmann::json::parse(response.body);
            if (!response_body.is_array() || !std::all_of(response_body.begin(), response_body.end(), [](const nlohmann::json& session)
                {
                    return session.is_object() && session.contains("conversation_id") && session.at("conversation_id").is_string()
                        && session.contains("is_done") && session.at("is_done").is_boolean()
                        && session.contains("total_bytes") && session.at("total_bytes").is_number_integer()
                        && session.contains("started_at") && session.at("started_at").is_number_integer()
                        && session.contains("completed_at") && session.at("completed_at").is_number_integer();
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp stream lookup response must be an array of session records" });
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
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp stream cancellation must return an empty 204 response" });
            }
        }

        public_api::HttpStreamResponseData StreamKcGeneration(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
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
                body = nlohmann::json::parse(cfg.llm.api_options);
                if (!body.is_object() || (body.contains("genkey") && (!body.at("genkey").is_string() || body.at("genkey").get<std::string>().empty())))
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
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                const auto is_boolean_string = [](const nlohmann::json& value)
                {
                    return value.is_string() && (value == "true" || value == "false");
                };
                if (!response_json.is_object() || !response_json.contains("success") || !is_boolean_string(response_json.at("success"))
                    || !response_json.contains("done") || !is_boolean_string(response_json.at("done")))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp abort response must contain string success and done fields set to true or false" });
                }
            }
            else if (action == "logprobs")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || (response_json.contains("logprobs")
                    && !response_json.at("logprobs").is_null() && !response_json.at("logprobs").is_object()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp last_logprobs response must be an object with an optional nullable logprobs object" });
                }
            }
            return response.body;
        }
    } // namespace llm
} // namespace hermit
