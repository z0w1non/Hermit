#include <algorithm>
#include <chrono>
#include <string>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    namespace llm
    {
        std::string CreateLmstudioDecision(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty() || !body.contains("input")
                || (!body.at("input").is_string() && !body.at("input").is_array())
                || !body.contains("questions") || !body.at("questions").is_array()
                || body.at("questions").empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Decisions request requires a non-empty model, string or array input, and non-empty questions array" });
            }
            const nlohmann::json& questions{ body.at("questions") };
            if (std::any_of(questions.begin(), questions.end(), [](const nlohmann::json& question)
                { return !question.is_object() || !question.contains("type") || !question.at("type").is_string()
                    || !question.contains("instructions") || (!question.at("instructions").is_string() && !question.at("instructions").is_array()); }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Decisions questions require type and string or array instructions" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/decisions", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("answers") || !response_json.at("answers").is_array())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio Decisions API returned an invalid response object" });
            }
            return response.body;
        }

        std::string CreateVllmDecision(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.backend_name != "vllm" || !executor)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Decisions requires the vllm backend and an HTTP executor" });
            }
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty() || !body.contains("input")
                || (!body.at("input").is_string() && !body.at("input").is_array())
                || !body.contains("questions") || !body.at("questions").is_array()
                || body.at("questions").empty() || body.at("questions").size() > 64
                || (body.contains("safety_identifier") && !body.at("safety_identifier").is_string())
                || (body.contains("joint") && !body.at("joint").is_boolean()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Decisions requires a model, text input, 1 to 64 questions, and valid optional fields" });
            }
            if (body.at("input").is_array())
            {
                for (const nlohmann::json& message : body.at("input"))
                {
                    if (!message.is_object() || !message.contains("role") || message.at("role") != "user"
                        || !message.contains("content")
                        || (!message.at("content").is_string() && !message.at("content").is_array()))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM Decisions input messages require user role and string or input_text content" });
                    }
                    if (message.at("content").is_array())
                    {
                        for (const nlohmann::json& part : message.at("content"))
                        {
                            if (!part.is_object() || !part.contains("type") || part.at("type") != "input_text"
                                || !part.contains("text") || !part.at("text").is_string())
                            {
                                hermit::ThrowException(CommandLineException{} << error_info::Description{
                                    "vLLM Decisions input content parts must be input_text objects with string text" });
                            }
                        }
                    }
                }
            }
            const auto is_text_instruction{ [](const nlohmann::json& instructions)
            {
                if (instructions.is_string()) return true;
                return instructions.is_array() && !instructions.empty()
                    && std::all_of(instructions.begin(), instructions.end(), [](const nlohmann::json& part)
                        { return part.is_object() && part.contains("type") && part.at("type") == "input_text"
                            && part.contains("text") && part.at("text").is_string(); });
            } };
            for (const nlohmann::json& question : body.at("questions"))
            {
                if (!question.is_object() || !question.contains("type") || !question.at("type").is_string()
                    || !question.contains("instructions") || !is_text_instruction(question.at("instructions"))
                    || (question.contains("name") && !question.at("name").is_null() && !question.at("name").is_string()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Decisions questions require a supported type, string instructions, and an optional string name" });
                }
                const std::string& type{ question.at("type").get_ref<const std::string&>() };
                if (type == "predicate") continue;
                if (type == "choice")
                {
                    if (!question.contains("choices") || !question.at("choices").is_array()
                        || question.at("choices").size() < 2 || question.at("choices").size() > 255
                        || std::any_of(question.at("choices").begin(), question.at("choices").end(), [](const nlohmann::json& choice)
                            { return !choice.is_object() || !choice.contains("value")
                                || (!choice.at("value").is_string() && !choice.at("value").is_boolean()); }))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM Decisions choice questions require 2 to 255 choices with string or boolean values" });
                    }
                    continue;
                }
                if (type == "score")
                {
                    if (!question.contains("levels") || !question.at("levels").is_array()
                        || question.at("levels").size() < 2 || question.at("levels").size() > 10
                        || std::any_of(question.at("levels").begin(), question.at("levels").end(), [](const nlohmann::json& level)
                            { return !level.is_object() || !level.contains("label") || !level.at("label").is_string()
                                || (level.contains("description") && !level.at("description").is_string()); }))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM Decisions score questions require 2 to 10 labeled levels" });
                    }
                    continue;
                }
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Decisions question type must be predicate, choice, or score" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/decisions", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("answers") || !response_json.at("answers").is_array()
                || response_json.at("answers").size() != body.at("questions").size()
                || (response_json.contains("usage") && !response_json.at("usage").is_object()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Decisions API response must contain one answer per question and optional object usage" });
            }
            for (const nlohmann::json& answer : response_json.at("answers"))
            {
                if (!answer.is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Decisions API answers must be objects" });
                }
            }
            return response.body;
        }

    } // namespace llm
} // namespace hermit
