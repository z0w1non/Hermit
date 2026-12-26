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
#include "vllm_cache_salt_internal.hpp"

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
            const nlohmann::ordered_json body = llm::internal::ParseOrderedGenerationJson(cfg.llm.api_options);
            if (!body.is_object() || (body.contains("model") && !body.at("model").is_null()
                    && !body.at("model").is_string()) || !body.contains("state")
                || !body.contains("questions") || !body.at("questions").is_object()
                || body.at("questions").empty()
                || (body.contains("joint") && !body.at("joint").is_boolean())
                || (body.contains("cache_salt") && !internal::IsValidVllmCacheSalt(body.at("cache_salt")))
                || (body.contains("instructions") && !body.at("instructions").is_null() && !body.at("instructions").is_string())
                || (body.contains("chat_template_kwargs") && !body.at("chat_template_kwargs").is_null() && !body.at("chat_template_kwargs").is_object())
                || (body.contains("priority") && !body.at("priority").is_number_integer())
                || (body.contains("request_id") && !body.at("request_id").is_string()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM System One requires state and non-empty questions with valid optional fields" });
            }
            for (const char* field : { "images", "audio", "videos" })
            {
                if (body.contains(field) && !body.at(field).is_null()
                    && (!body.at(field).is_array() || std::any_of(body.at(field).begin(), body.at(field).end(),
                        [](const auto& item) { return !item.is_string(); })))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM System One media must be arrays of strings" });
                }
            }
            for (const auto& [field, value] : body.items())
            {
                static_cast<void>(value);
                if (field != "model" && field != "state" && field != "questions" && field != "instructions"
                    && field != "images" && field != "audio" && field != "videos" && field != "chat_template_kwargs"
                    && field != "joint" && field != "cache_salt" && field != "priority" && field != "request_id")
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM System One request contains an unsupported field" });
                }
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                if (question_id.empty() || !question.is_object() || !question.contains("type")
                    || !question.at("type").is_string()
                    || (question.at("type") != "choice" && question.at("type") != "noul" && question.at("type") != "score"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM System One questions require an ID and supported type" });
                }
                for (const auto& [field, value] : question.items())
                {
                    static_cast<void>(value);
                    if (field != "type" && field != "instructions" && field != "criteria")
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM System One question contains an unsupported field" });
                    }
                }
                if (question.at("type") == "choice")
                {
                    bool valid_criteria{ question.contains("criteria") && question.at("criteria").is_object()
                        && !question.at("criteria").empty() };
                    if (!valid_criteria)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM System One choice questions require a non-empty criteria object" });
                    }
                }
                else if (question.at("type") == "score")
                {
                    if (!question.contains("criteria") || !question.at("criteria").is_array()
                        || question.at("criteria").size() < 2)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM System One score questions require at least two criteria" });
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
                            static_cast<void>(description);
                            valid_criteria = valid_criteria && (criterion_name == "true" || criterion_name == "false");
                        }
                    }
                    if (!valid_criteria)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM System One noul criteria must be null or an object with true/false keys" });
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
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            const auto numeric_map{ [](const nlohmann::json& value)
            {
                return value.is_object() && std::all_of(value.begin(), value.end(), [](const auto& item) { return item.is_number(); });
            } };
            if (!response_json.is_object() || !response_json.contains("id") || !response_json.at("id").is_string()
                || !response_json.contains("object") || response_json.at("object") != "structured_decision"
                || !response_json.contains("created") || !response_json.at("created").is_number_integer()
                || !response_json.contains("model") || !response_json.at("model").is_string()
                || !response_json.contains("answers") || !response_json.at("answers").is_object()
                || !response_json.contains("diagnostics") || !response_json.at("diagnostics").is_object()
                || !response_json.contains("usage") || !response_json.at("usage").is_object()
                || !response_json.at("usage").contains("input_tokens") || !response_json.at("usage").at("input_tokens").is_number_integer()
                || !response_json.at("usage").contains("output_tokens") || !response_json.at("usage").at("output_tokens").is_number_integer()
                || (response_json.contains("joint") && !response_json.at("joint").is_null()
                    && (!response_json.at("joint").is_object() || !response_json.at("joint").contains("canvases")
                        || !response_json.at("joint").at("canvases").is_array())))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM System One API returned an invalid response object" });
            }
            if (response_json.contains("joint") && !response_json.at("joint").is_null())
            {
                for (const auto& canvas : response_json.at("joint").at("canvases"))
                {
                    if (!canvas.is_object() || !canvas.contains("questions") || !canvas.at("questions").is_array()
                        || !canvas.contains("width") || !canvas.at("width").is_number_integer()
                        || !canvas.contains("slots") || !canvas.at("slots").is_array()
                        || canvas.at("questions").size() != canvas.at("slots").size()
                        || std::any_of(canvas.at("questions").begin(), canvas.at("questions").end(), [](const auto& id) { return !id.is_string(); })
                        || std::any_of(canvas.at("slots").begin(), canvas.at("slots").end(), [](const auto& slot) { return !slot.is_number_integer(); }))
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM System One response contains an invalid joint canvas" });
                    }
                    for (const auto& id : canvas.at("questions"))
                    {
                        if (!body.at("questions").contains(id.get_ref<const std::string&>()))
                        {
                            hermit::ThrowException(CommandLineException{} << error_info::Description{
                                "vLLM System One joint canvas references an unknown question" });
                        }
                    }
                }
            }
            for (const auto& [question_id, question] : body.at("questions").items())
            {
                if (!response_json.at("answers").contains(question_id) || !response_json.at("answers").at(question_id).is_object()
                    || !response_json.at("answers").at(question_id).contains("type")
                    || response_json.at("answers").at(question_id).at("type") != question.at("type"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM System One response is missing a required answer" });
                }
                const auto& answer{ response_json.at("answers").at(question_id) };
                const auto& diagnostics{ response_json.at("diagnostics") };
                bool matching_options{ true };
                const auto& probabilities{ answer.contains("probabilities") ? answer.at("probabilities") : nlohmann::json(nullptr) };
                if (probabilities.is_object())
                {
                    if (question.at("type") == "noul")
                        matching_options = probabilities.size() == 2 && probabilities.contains("yes") && probabilities.contains("no");
                    else if (question.at("type") == "choice")
                    {
                        const auto& criteria{ question.at("criteria") };
                        matching_options = probabilities.size() == criteria.size() && answer.contains("choice")
                            && answer.at("choice").is_string() && criteria.contains(answer.at("choice").get<std::string>());
                        for (const auto& [key, value] : criteria.items())
                        {
                            static_cast<void>(value);
                            matching_options = matching_options && probabilities.contains(key);
                        }
                    }
                    else
                    {
                        const auto& criteria{ question.at("criteria") };
                        matching_options = probabilities.size() == criteria.size() && answer.contains("legend")
                            && answer.at("legend").is_object() && answer.at("legend").size() == criteria.size();
                        for (std::size_t index{}; matching_options && index < criteria.size(); ++index)
                        {
                            const auto key{ std::to_string(index) };
                            matching_options = probabilities.contains(key) && answer.at("legend").contains(key)
                                && (!criteria.at(index).is_string() || answer.at("legend").at(key) == criteria.at(index));
                        }
                    }
                }
                const bool valid_answer{ answer.contains("probabilities") && numeric_map(answer.at("probabilities"))
                    && matching_options
                    && answer.contains("confidence") && answer.at("confidence").is_number()
                    && (question.at("type") == "noul" ? answer.contains("noul") && answer.at("noul").is_number()
                        : question.at("type") == "choice" ? answer.contains("choice") && answer.at("choice").is_string()
                        : answer.contains("score") && answer.at("score").is_number() && answer.contains("legend")
                            && answer.at("legend").is_object() && std::all_of(answer.at("legend").begin(), answer.at("legend").end(),
                                [](const auto& item) { return item.is_string(); })) };
                if (!valid_answer || !diagnostics.contains(question_id) || !diagnostics.at(question_id).is_object()
                    || !diagnostics.at(question_id).contains("label_mass") || !diagnostics.at(question_id).at("label_mass").is_number()
                    || !diagnostics.at(question_id).contains("argmax_is_label") || !diagnostics.at(question_id).at("argmax_is_label").is_boolean())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM System One response contains an invalid answer or diagnostics" });
                }
            }
            return response.body;
        }

    } // namespace llm
} // namespace hermit
