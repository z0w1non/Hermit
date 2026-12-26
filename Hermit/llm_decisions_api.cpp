#include <algorithm>
#include <chrono>
#include <set>
#include <string>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"
#include "vllm_cache_salt_internal.hpp"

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
            const auto character_count{ [](const std::string& value)
            {
                return std::count_if(value.begin(), value.end(), [](unsigned char byte)
                    { return (byte & 0xc0U) != 0x80U; });
            } };
            if (cfg.llm.backend_name != "vllm" || !executor)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Decisions requires the vllm backend and an HTTP executor" });
            }
            const nlohmann::json body = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || character_count(body.at("model").get_ref<const std::string&>()) > 1048576 || !body.contains("input")
                || (!body.at("input").is_string() && !body.at("input").is_array())
                || !body.contains("questions") || !body.at("questions").is_array()
                || body.at("questions").empty() || body.at("questions").size() > 200
                || (body.contains("safety_identifier") && !body.at("safety_identifier").is_null()
                    && (!body.at("safety_identifier").is_string() || character_count(body.at("safety_identifier").get_ref<const std::string&>()) > 128))
                || (body.contains("cache_salt") && !internal::IsValidVllmCacheSalt(body.at("cache_salt")))
                || (body.contains("joint") && !body.at("joint").is_boolean()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Decisions requires a model, text input, 1 to 200 questions, and valid optional fields" });
            }
            for (const auto& [field, value] : body.items())
            {
                static_cast<void>(value);
                if (field != "model" && field != "input" && field != "questions" && field != "safety_identifier"
                    && field != "joint" && field != "cache_salt")
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Decisions request contains an unsupported field" });
            }
            if (body.at("input").is_string() && character_count(body.at("input").get_ref<const std::string&>()) > 10485760)
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "vLLM Decisions input is too long" });
            if (body.at("input").is_array())
            {
                if (body.at("input").size() > 131072)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{ "Too many vLLM Decisions input messages" });
                for (const nlohmann::json& message : body.at("input"))
                {
                    if (!message.is_object() || !message.contains("role") || message.at("role") != "user"
                        || !message.contains("content")
                        || (!message.at("content").is_string() && !message.at("content").is_array())
                        || (message.contains("type") && message.at("type") != "message")
                        || message.size() > (message.contains("type") ? 3U : 2U)
                        || (message.at("content").is_string() && character_count(message.at("content").get_ref<const std::string&>()) > 10485760)
                        || (message.at("content").is_array() && message.at("content").size() > 16384))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM Decisions input messages require user role and string or input_text content" });
                    }
                    if (message.at("content").is_array())
                    {
                        for (const nlohmann::json& part : message.at("content"))
                        {
                            if (!part.is_object() || !part.contains("type") || part.at("type") != "input_text"
                                || !part.contains("text") || !part.at("text").is_string() || part.size() != 2
                                || character_count(part.at("text").get_ref<const std::string&>()) > 10485760)
                            {
                                hermit::ThrowException(CommandLineException{} << error_info::Description{
                                    "vLLM Decisions input content parts must be input_text objects with string text" });
                            }
                        }
                    }
                }
            }
            for (const nlohmann::json& question : body.at("questions"))
            {
                if (!question.is_object() || !question.contains("type") || !question.at("type").is_string()
                    || !question.contains("instructions") || !question.at("instructions").is_string()
                    || character_count(question.at("instructions").get_ref<const std::string&>()) > 1048576
                    || (question.contains("name") && (!question.at("name").is_string()
                        || character_count(question.at("name").get_ref<const std::string&>()) > 1048576)))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Decisions questions require a supported type, string instructions, and an optional string name" });
                }
                const std::string& type{ question.at("type").get_ref<const std::string&>() };
                for (const auto& [field, value] : question.items())
                {
                    static_cast<void>(value);
                    if (field != "type" && field != "name" && field != "instructions"
                        && !(type == "choice" && field == "choices") && !(type == "score" && field == "levels"))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM Decisions question contains an unsupported field" });
                }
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
                    std::set<std::string> values;
                    for (const auto& choice : question.at("choices"))
                    {
                        if (choice.size() > (choice.contains("description") ? 2U : 1U)
                            || !values.insert(choice.at("value").dump()).second
                            || (choice.contains("description") && (!choice.at("description").is_string()
                                || character_count(choice.at("description").get_ref<const std::string&>()) > 1048576)))
                        {
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "vLLM Decisions choice values must be distinct and descriptions must be valid strings" });
                        }
                    }
                    continue;
                }
                if (type == "score")
                {
                    if (!question.contains("levels") || !question.at("levels").is_array()
                        || question.at("levels").size() < 2 || question.at("levels").size() > 10
                        || std::any_of(question.at("levels").begin(), question.at("levels").end(), [&character_count](const nlohmann::json& level)
                            { return !level.is_object() || !level.contains("label") || !level.at("label").is_string()
                                || level.size() > (level.contains("description") ? 2U : 1U)
                                || character_count(level.at("label").get_ref<const std::string&>()) > 1048576
                                || (level.contains("description") && (!level.at("description").is_string()
                                    || character_count(level.at("description").get_ref<const std::string&>()) > 1048576)); }))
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
                || !response_json.contains("model") || !response_json.at("model").is_string()
                || !response_json.contains("usage") || !response_json.at("usage").is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Decisions API response must contain model, usage, and one answer per question" });
            }
            const auto& usage{ response_json.at("usage") };
            if (!usage.contains("input_tokens") || !usage.at("input_tokens").is_number_integer()
                || !usage.contains("output_tokens") || !usage.at("output_tokens").is_number_integer()
                || !usage.contains("total_tokens") || !usage.at("total_tokens").is_number_integer()
                || !usage.contains("input_tokens_details") || !usage.at("input_tokens_details").is_object()
                || !usage.contains("output_tokens_details") || !usage.at("output_tokens_details").is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM Decisions API returned invalid token usage" });
            }
            for (const auto& [field, details] : usage.items())
            {
                if ((field == "input_tokens_details" || field == "output_tokens_details")
                    && std::any_of(details.begin(), details.end(), [](const auto& item) { return !item.is_number_integer(); }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Decisions API returned invalid token details" });
                }
            }
            for (std::size_t index{}; index < body.at("questions").size(); ++index)
            {
                const auto& answer{ response_json.at("answers").at(index) };
                const auto& type{ body.at("questions").at(index).at("type") };
                const auto& question{ body.at("questions").at(index) };
                const bool common{ answer.is_object() && answer.contains("name")
                    && (answer.at("name").is_null() || answer.at("name").is_string())
                    && answer.at("name") == (question.contains("name") ? question.at("name") : nlohmann::json(nullptr))
                    && (!answer.contains("type") || answer.at("type") == type) };
                bool valid{ common };
                if (valid && type == "predicate") valid = answer.contains("probability") && answer.at("probability").is_number();
                else if (valid)
                {
                    valid = answer.contains("confidence") && answer.at("confidence").is_number()
                        && answer.contains("probabilities") && answer.at("probabilities").is_array()
                        && (type == "choice" ? answer.contains("choice") && (answer.at("choice").is_string() || answer.at("choice").is_boolean())
                            : answer.contains("score") && answer.at("score").is_number());
                    const auto& options{ question.at(type == "choice" ? "choices" : "levels") };
                    if (valid) valid = answer.at("probabilities").size() == options.size();
                    bool selected{};
                    if (valid) for (std::size_t option{}; option < options.size(); ++option)
                    {
                        const auto& item{ answer.at("probabilities").at(option) };
                        if (!item.is_object() || !item.contains("probability") || !item.at("probability").is_number()
                            || !item.contains("value") || (type == "choice" ? !item.at("value").is_string() && !item.at("value").is_boolean()
                                : !item.at("value").is_number_integer() || !item.contains("label") || !item.at("label").is_string()))
                        {
                            valid = false;
                            break;
                        }
                        if (type == "choice")
                        {
                            valid = item.at("value") == options.at(option).at("value");
                            selected = selected || answer.at("choice") == item.at("value");
                        }
                        else valid = item.at("value") == option && item.at("label") == options.at(option).at("label");
                        if (!valid) break;
                    }
                    if (valid && type == "choice") valid = selected;
                }
                if (!valid)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM Decisions API returned an invalid answer" });
                }
            }
            return response.body;
        }

    } // namespace llm
} // namespace hermit
