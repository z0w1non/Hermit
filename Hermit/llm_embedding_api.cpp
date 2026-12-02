#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "llm.hpp"
#include "public_http_adapter.hpp"

namespace hermit::llm
{
    std::string CreateEmbeddings(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        if (cfg.llm.model.empty() && cfg.llm.backend_name != "tg")
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{ "embeddings create requires --llm-model" });
        }

        const bool lmstudio_rest_v0{ cfg.llm.backend_name == "lmstudio" && cfg.llm.embedding_target == "/api/v0/embeddings" };
        const bool llama_cpp_native_embedding{ cfg.llm.backend_name == "llama-cpp"
            && cfg.llm.embedding_target == "/embedding" };
        const bool llama_cpp_embeddings{ cfg.llm.backend_name == "llama-cpp"
            && cfg.llm.embedding_target == "/embeddings" };
        const bool llama_cpp_openai_embeddings{ cfg.llm.backend_name == "llama-cpp"
            && cfg.llm.embedding_target == "/v1/embeddings" };
        const bool ollama_compatible_embeddings{ (cfg.llm.backend_name == "ollama" || cfg.llm.backend_name == "kc")
            && cfg.llm.embedding_target == "/api/embed" };
        const bool kc_native_embeddings{ cfg.llm.backend_name == "kc"
            && cfg.llm.embedding_target == "/api/extra/embeddings" };
        const bool ollama_legacy_embeddings{ cfg.llm.backend_name == "ollama" && cfg.llm.embedding_target == "/api/embeddings" };
        const bool openai_compatible_embeddings{ ((cfg.llm.backend_name == "ollama" || cfg.llm.backend_name == "kc")
            && cfg.llm.embedding_target == "/v1/embeddings") || kc_native_embeddings };
        const std::string_view input_key{ llama_cpp_native_embedding ? "content" : ollama_legacy_embeddings ? "prompt" : "input" };
        nlohmann::json input = cfg.llm.prompt;
        if (!cfg.llm.embedding_inputs.empty())
        {
            if (lmstudio_rest_v0 || llama_cpp_native_embedding || ollama_legacy_embeddings || kc_native_embeddings)
            {
                if (cfg.llm.embedding_inputs.size() != 1)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        lmstudio_rest_v0
                            ? "LM Studio REST v0 embeddings accepts one input text; use --llm-prompt or one --llm-embedding-input"
                            : llama_cpp_native_embedding
                                ? "llama.cpp /embedding accepts one input; use --llm-prompt or one --llm-embedding-input"
                                : ollama_legacy_embeddings
                                    ? "Ollama /api/embeddings accepts one input; use --llm-prompt or one --llm-embedding-input"
                                    : "KoboldCpp /api/extra/embeddings accepts one input; use --llm-prompt or one --llm-embedding-input" });
                }
                input = cfg.llm.embedding_inputs.front();
            }
            else
            {
                input = nlohmann::json::array();
                for (const std::string& text : cfg.llm.embedding_inputs) input.push_back(text);
            }
        }

        nlohmann::json body{ { input_key, std::move(input) } };
        if (!cfg.llm.model.empty()) body["model"] = cfg.llm.model;
        if (!llama_cpp_native_embedding && !ollama_compatible_embeddings && !ollama_legacy_embeddings
            && !lmstudio_rest_v0 && !kc_native_embeddings)
        {
            body["encoding_format"] = "float";
        }
        if (!cfg.llm.embedding_options.empty())
        {
            nlohmann::json extra_options{ nlohmann::json::parse(cfg.llm.embedding_options) };
            const bool has_input_override{ extra_options.is_object() && extra_options.contains(input_key) };
            const std::string_view other_input_key{ llama_cpp_native_embedding ? "input" : "content" };
            if (!extra_options.is_object() || extra_options.contains("model")
                || (extra_options.contains("input") && !has_input_override)
                || (extra_options.contains("content") && !has_input_override)
                || (has_input_override && !llama_cpp_native_embedding && !llama_cpp_embeddings
                    && !llama_cpp_openai_embeddings && !openai_compatible_embeddings)
                || (has_input_override && kc_native_embeddings)
                || (has_input_override && (!cfg.llm.embedding_inputs.empty() || !cfg.llm.prompt.empty()))
                || (lmstudio_rest_v0 && extra_options.contains("encoding_format")))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    lmstudio_rest_v0
                        ? "--llm-embedding-options for LM Studio REST v0 must be a JSON object without input, model, or encoding_format"
                        : "--llm-embedding-options contains a reserved field or conflicts with the selected input" });
            }
            if (has_input_override)
            {
                if (llama_cpp_native_embedding)
                {
                    body[input_key] = extra_options.at(input_key);
                }
                else
                {
                    const nlohmann::json& embedding_input{ extra_options.at(input_key) };
                    const bool valid_multimodal_input{ embedding_input.is_array() && !embedding_input.empty()
                        && std::all_of(embedding_input.begin(), embedding_input.end(), [](const nlohmann::json& item)
                        {
                            return item.is_object() && item.contains("content") && item.at("content").is_array()
                                && !item.at("content").empty()
                                && std::all_of(item.at("content").begin(), item.at("content").end(), [](const nlohmann::json& part)
                                {
                                    return part.is_object() && part.contains("type") && part.at("type").is_string();
                                });
                        }) };
                    if (!valid_multimodal_input)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "llama.cpp embedding input override must be a non-empty array of content-part objects" });
                    }
                    body[input_key] = embedding_input;
                }
                extra_options.erase(input_key);
            }
            if (extra_options.contains(other_input_key))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--llm-embedding-options uses the wrong input field for the selected llama.cpp endpoint" });
            }
            body.update(extra_options);
        }
        if (kc_native_embeddings && (!body.contains("input") || !body.at("input").is_string()
            || body.at("input").get_ref<const std::string&>().empty()
            || (body.contains("truncate") && !body.at("truncate").is_boolean())))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "KoboldCpp /api/extra/embeddings requires one non-empty input string and an optional boolean truncate" });
        }
        if (ollama_legacy_embeddings && (!body.contains("prompt") || !body.at("prompt").is_string()
            || body.at("prompt").get_ref<const std::string&>().empty()))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "Ollama /api/embeddings requires one non-empty prompt" });
        }

        public_api::HttpTransportOptions options;
        options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
        options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
        if (!cfg.llm.api_key.empty()) options.authorization = "Bearer " + cfg.llm.api_key;

        const public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.llm.host, cfg.llm.port, cfg.llm.embedding_target, body.dump(), std::move(options)) };
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (lmstudio_rest_v0)
        {
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            if (!response_json.is_object() || !response_json.contains("object") || response_json.at("object") != "list"
                || !response_json.contains("data") || !response_json.at("data").is_array()
                || !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& item)
                {
                    return item.is_object() && item.contains("object") && item.at("object") == "embedding"
                        && item.contains("embedding") && item.at("embedding").is_array()
                        && std::all_of(item.at("embedding").begin(), item.at("embedding").end(), [](const nlohmann::json& value)
                        {
                            return value.is_number();
                        })
                        && item.contains("index") && item.at("index").is_number_integer();
                })
                || !response_json.contains("model") || !response_json.at("model").is_string()
                || !response_json.contains("usage") || !response_json.at("usage").is_object()
                || !response_json.at("usage").contains("prompt_tokens") || !response_json.at("usage").at("prompt_tokens").is_number()
                || !response_json.at("usage").contains("total_tokens") || !response_json.at("usage").at("total_tokens").is_number())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio REST v0 embeddings response must contain embedding records, model, and usage" });
            }
        }
        else if (openai_compatible_embeddings)
        {
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            const std::size_t expected_count{ body.at("input").is_string() ? 1
                : body.at("input").is_array() ? body.at("input").size() : 0 };
            const bool valid_records{ response_json.is_object() && response_json.contains("object")
                && response_json.at("object") == "list" && response_json.contains("data")
                && response_json.at("data").is_array() && response_json.at("data").size() == expected_count
                && expected_count > 0 && std::all_of(response_json.at("data").begin(), response_json.at("data").end(),
                    [](const nlohmann::json& item)
                    {
                        return item.is_object() && item.contains("object") && item.at("object") == "embedding"
                            && item.contains("embedding") && item.at("embedding").is_array()
                            && !item.at("embedding").empty()
                            && std::all_of(item.at("embedding").begin(), item.at("embedding").end(),
                                [](const nlohmann::json& value) { return value.is_number(); })
                            && item.contains("index") && item.at("index").is_number_integer();
                    }) && response_json.contains("model") && response_json.at("model").is_string()
                && !response_json.at("model").get_ref<const std::string&>().empty()
                && response_json.contains("usage") && response_json.at("usage").is_object()
                && response_json.at("usage").contains("prompt_tokens")
                && response_json.at("usage").at("prompt_tokens").is_number_integer()
                && response_json.at("usage").at("prompt_tokens").get<std::int64_t>() >= 0
                && response_json.at("usage").contains("total_tokens")
                && response_json.at("usage").at("total_tokens").is_number_integer()
                && response_json.at("usage").at("total_tokens").get<std::int64_t>() >= 0 };
            if (!valid_records)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible embeddings response must contain one valid embedding record per input, model, and usage" });
            }
        }
        else if (ollama_legacy_embeddings)
        {
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            const bool valid_embedding{ response_json.is_object() && response_json.contains("embedding")
                && response_json.at("embedding").is_array() && !response_json.at("embedding").empty()
                && std::all_of(response_json.at("embedding").begin(), response_json.at("embedding").end(),
                    [](const nlohmann::json& value) { return value.is_number(); }) };
            if (!valid_embedding)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama /api/embeddings response must contain a non-empty numeric embedding vector" });
            }
        }
        else if (ollama_compatible_embeddings)
        {
            const nlohmann::json response_json{ nlohmann::json::parse(response.body) };
            const nlohmann::json& embeddings{ response_json.is_object() && response_json.contains("embeddings")
                ? response_json.at("embeddings") : nlohmann::json{} };
            const nlohmann::json& request_input{ body.at("input") };
            const std::size_t expected_count{ request_input.is_string() ? 1 : request_input.is_array()
                ? request_input.size() : 0 };
            const bool valid_vectors{ embeddings.is_array() && embeddings.size() == expected_count
                && expected_count > 0 && std::all_of(embeddings.begin(), embeddings.end(), [](const nlohmann::json& vector)
                {
                    return vector.is_array() && !vector.empty()
                        && std::all_of(vector.begin(), vector.end(), [](const nlohmann::json& value) { return value.is_number(); });
                }) };
            const bool consistent_dimensions{ valid_vectors && std::all_of(embeddings.begin(), embeddings.end(),
                [&embeddings](const nlohmann::json& vector)
                {
                    return vector.size() == embeddings.front().size();
                }) };
            bool valid_metrics{ true };
            for (const char* field : { "total_duration", "load_duration", "prompt_eval_count" })
            {
                if (response_json.is_object() && response_json.contains(field)
                    && (!response_json.at(field).is_number_integer() || response_json.at(field).get<std::int64_t>() < 0))
                {
                    valid_metrics = false;
                }
            }
            if (!response_json.is_object() || !response_json.contains("model") || !response_json.at("model").is_string()
                || response_json.at("model").get<std::string>().empty() || !valid_vectors || !consistent_dimensions || !valid_metrics)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama-compatible /api/embed response must contain a model, one consistent numeric vector per input, and valid metrics" });
            }
        }
        return response.body;
    }
}
