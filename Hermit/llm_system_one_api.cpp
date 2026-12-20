#include <algorithm>
#include <chrono>
#include <cstdint>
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
        std::string CreateLmstudioSystemOne(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty() || !body.contains("state")
                || (!body.at("state").is_string() && !body.at("state").is_object() && !body.at("state").is_array())
                || !body.contains("questions") || !body.at("questions").is_object() || body.at("questions").empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio System One requires model, state, and a non-empty questions object" });
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                if (question_id.empty() || !question.is_object() || !question.contains("type")
                    || !question.at("type").is_string()
                    || (question.at("type") != "noul" && question.at("type") != "choice" && question.at("type") != "score")
                    || !question.contains("instructions") || !question.at("instructions").is_string())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio System One questions require IDs, supported type, and string instructions" });
                }
                if ((question.at("type") == "choice" && (!question.contains("criteria")
                        || !question.at("criteria").is_object() || question.at("criteria").empty()))
                    || (question.at("type") == "score" && (!question.contains("criteria")
                        || !question.at("criteria").is_array() || question.at("criteria").empty())))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio System One choice/score questions require non-empty criteria" });
                }
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/systemone", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseGenerationJson(response.body);
            if (!response_json.is_object() || !response_json.contains("answers") || !response_json.at("answers").is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio System One API returned an invalid response object" });
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                if (!response_json.at("answers").contains(question_id))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio System One response is missing a required answer" });
                }
            }
            return response.body;
        }

        std::string CreateOllamaSystemOne(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.backend_name != "ollama" || !executor)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama System One requires the ollama backend and an HTTP executor" });
            }
            const nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            const bool valid_state{ body.is_object() && body.contains("state")
                && ((body.at("state").is_string() && !body.at("state").get_ref<const std::string&>().empty())
                    || body.at("state").is_object() || body.at("state").is_array()) };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty() || !valid_state
                || !body.contains("questions") || !body.at("questions").is_object()
                || body.at("questions").empty() || body.at("questions").size() > 64
                || (body.contains("images") && (!body.at("images").is_array()
                    || std::any_of(body.at("images").begin(), body.at("images").end(), [](const auto& image)
                        { return !image.is_string(); })))
                || (body.contains("keep_alive") && !body.at("keep_alive").is_string()
                    && !body.at("keep_alive").is_number_integer())
                || body.contains("stream") || body.contains("tools"))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama System One requires model, non-empty string/object/array state, 1 to 64 questions, optional base64 images and keep_alive; streaming and tools are unsupported" });
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                if (question_id.empty() || !question.is_object() || !question.contains("type")
                    || !question.at("type").is_string()
                    || (question.at("type") != "choice" && question.at("type") != "noul" && question.at("type") != "score")
                    || (question.contains("instructions") && !question.at("instructions").is_string()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama System One questions require an ID, supported type, and optional string instructions" });
                }
                if (question.at("type") == "choice")
                {
                    bool valid_criteria{ question.contains("criteria") && question.at("criteria").is_object()
                        && question.at("criteria").size() >= 2 && question.at("criteria").size() <= 26 };
                    if (valid_criteria)
                    {
                        for (const auto& [criterion_name, description] : question.at("criteria").items())
                        {
                            static_cast<void>(criterion_name);
                            valid_criteria = valid_criteria && description.is_string();
                        }
                    }
                    if (!valid_criteria)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Ollama System One choice questions require 2 to 26 named string criteria" });
                    }
                }
                else if (question.at("type") == "score"
                    && (!question.contains("criteria") || !question.at("criteria").is_array()
                        || question.at("criteria").size() < 2 || question.at("criteria").size() > 10
                        || std::any_of(question.at("criteria").begin(), question.at("criteria").end(), [](const auto& criterion)
                            { return !criterion.is_string(); })))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama System One score questions require 2 to 10 string criteria" });
                }
                else if (question.at("type") == "noul" && question.contains("criteria"))
                {
                    bool valid_criteria{ question.at("criteria").is_object() };
                    if (valid_criteria)
                    {
                        for (const auto& [criterion_name, description] : question.at("criteria").items())
                        {
                            valid_criteria = valid_criteria && (criterion_name == "true" || criterion_name == "false")
                                && description.is_string();
                        }
                    }
                    if (!valid_criteria)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Ollama System One noul criteria must be an object with string true/false descriptions" });
                    }
                }
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/systemone", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseGenerationJson(response.body);
            if (!response_json.is_object() || !response_json.contains("model") || !response_json.at("model").is_string()
                || response_json.at("model") != body.at("model")
                || !response_json.contains("answers") || !response_json.at("answers").is_object()
                || !response_json.contains("usage") || !response_json.at("usage").is_object()
                || !response_json.at("usage").contains("input_tokens") || !response_json.at("usage").at("input_tokens").is_number_integer()
                || response_json.at("usage").at("input_tokens") < 0
                || !response_json.at("usage").contains("output_tokens") || !response_json.at("usage").at("output_tokens").is_number_integer()
                || response_json.at("usage").at("output_tokens") < 0)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama System One API returned an invalid response object" });
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                static_cast<void>(question);
                if (!response_json.at("answers").contains(question_id)
                    || !response_json.at("answers").at(question_id).is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama System One response is missing a required answer" });
                }
            }
            return response.body;
        }

        std::string CreateVllmSystemOne(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.backend_name != "vllm" || !executor)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM System One requires the vllm backend and an HTTP executor" });
            }
            const nlohmann::json body = llm::internal::ParseGenerationJson(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty() || !body.contains("state")
                || !body.contains("questions") || !body.at("questions").is_object()
                || body.at("questions").empty() || body.at("questions").size() > 64
                || (body.contains("joint") && !body.at("joint").is_boolean())
                || (body.contains("cache_salt") && !body.at("cache_salt").is_string()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM System One requires model, state, and 1 to 64 questions with valid optional fields" });
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                if (question_id.empty() || !question.is_object() || !question.contains("type")
                    || !question.at("type").is_string()
                    || (question.at("type") != "choice" && question.at("type") != "noul" && question.at("type") != "score")
                    || (question.contains("instructions") && !question.at("instructions").is_string()))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM System One questions require an ID, supported type, and optional string instructions" });
                }
                if (question.at("type") == "choice")
                {
                    bool valid_criteria{ question.contains("criteria") && question.at("criteria").is_object()
                        && !question.at("criteria").empty() && question.at("criteria").size() <= 255 };
                    if (valid_criteria)
                    {
                        for (const auto& [criterion_name, description] : question.at("criteria").items())
                        {
                            static_cast<void>(criterion_name);
                            valid_criteria = valid_criteria && (description.is_null() || description.is_string());
                        }
                    }
                    if (!valid_criteria)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM System One choice questions require 1 to 255 named criteria with string or null descriptions" });
                    }
                }
                else if (question.at("type") == "score")
                {
                    if (!question.contains("criteria") || !question.at("criteria").is_array()
                        || question.at("criteria").size() < 2 || question.at("criteria").size() > 10
                        || std::any_of(question.at("criteria").begin(), question.at("criteria").end(), [](const auto& criterion)
                            { return !criterion.is_string(); }))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM System One score questions require 2 to 10 string criteria" });
                    }
                }
                else
                {
                    bool valid_criteria{ !question.contains("criteria") || question.at("criteria").is_null()
                        || question.at("criteria").is_object() };
                    if (valid_criteria && question.contains("criteria") && question.at("criteria").is_object())
                    {
                        for (const auto& [criterion_name, description] : question.at("criteria").items())
                        {
                            valid_criteria = valid_criteria && (criterion_name == "true" || criterion_name == "false")
                                && description.is_string();
                        }
                    }
                    if (!valid_criteria)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM System One noul criteria must be null or an object with string true/false descriptions" });
                    }
                }
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/systemone", body.dump(), std::move(options)) };
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseGenerationJson(response.body);
            if (!response_json.is_object() || !response_json.contains("answers") || !response_json.at("answers").is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM System One API returned an invalid response object" });
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                if (!response_json.at("answers").contains(question_id) || !response_json.at("answers").at(question_id).is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM System One response is missing a required answer" });
                }
            }
            return response.body;
        }

    } // namespace llm
} // namespace hermit
