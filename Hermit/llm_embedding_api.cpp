#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "backend_operation_contract.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"

namespace hermit::llm
{
    public_api::HttpRequestData internal::BuildEmbeddingRequest(const Config& cfg)
    {
        const auto* contract{ internal::FindEmbeddingContract(cfg.llm.backend_name, cfg.llm.embedding_target) };
        if (cfg.llm.model.empty() && (contract ? contract->model_required : cfg.llm.backend_name != "text-generation-webui"))
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{ "embeddings create requires --model" });
        }

        const bool lmstudio_rest_v0{ cfg.llm.backend_name == "lm-studio" && cfg.llm.embedding_target == "/api/v0/embeddings" };
        const bool llama_cpp_native_embedding{ cfg.llm.backend_name == "llama-cpp"
            && cfg.llm.embedding_target == "/embedding" };
        const bool llama_cpp_embeddings{ cfg.llm.backend_name == "llama-cpp"
            && cfg.llm.embedding_target == "/embeddings" };
        const bool llama_cpp_openai_embeddings{ cfg.llm.backend_name == "llama-cpp"
            && cfg.llm.embedding_target == "/v1/embeddings" };
        const bool ollama_compatible_embeddings{ (cfg.llm.backend_name == "ollama" || cfg.llm.backend_name == "koboldcpp")
            && cfg.llm.embedding_target == "/api/embed" };
        const bool ollama_native_embeddings{ cfg.llm.backend_name == "ollama" && cfg.llm.embedding_target == "/api/embed" };
        const bool kc_native_embeddings{ cfg.llm.backend_name == "koboldcpp"
            && cfg.llm.embedding_target == "/api/extra/embeddings" };
        const bool ollama_legacy_embeddings{ cfg.llm.backend_name == "ollama" && cfg.llm.embedding_target == "/api/embeddings" };
        const bool vllm_openai_embeddings{ cfg.llm.backend_name == "vllm" && cfg.llm.embedding_target == "/v1/embeddings" };
        const bool openai_compatible_embeddings{ ((cfg.llm.backend_name == "ollama" || cfg.llm.backend_name == "koboldcpp")
            && cfg.llm.embedding_target == "/v1/embeddings") || kc_native_embeddings
            || vllm_openai_embeddings };
        const std::string_view input_key{ contract ? contract->input_field
            : llama_cpp_native_embedding ? "content" : ollama_legacy_embeddings ? "prompt" : "input" };
        nlohmann::json input = cfg.llm.prompt;
        nlohmann::json token_id_input;
        if (!cfg.llm.embedding_token_ids.empty())
        {
            if ((cfg.llm.backend_name != "text-generation-webui" && !vllm_openai_embeddings)
                || !cfg.llm.prompt.empty() || !cfg.llm.embedding_inputs.empty())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--embedding-token-ids is supported by Text Generation Web UI and vLLM /v1/embeddings, and cannot be combined with text input" });
            try
            {
                token_id_input = nlohmann::json::parse(cfg.llm.embedding_token_ids);
            }
            catch (const nlohmann::json::exception&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--embedding-token-ids must be a JSON array of non-negative integers or a batch of such arrays" });
            }
            const auto is_token_array = [](const nlohmann::json& value)
            {
                return value.is_array() && !value.empty()
                    && std::all_of(value.begin(), value.end(), [](const nlohmann::json& token)
                {
                    return token.is_number_integer() && (token.is_number_unsigned() || token.get<std::int64_t>() >= 0);
                });
            };
            const bool valid_single_input{ is_token_array(token_id_input) };
            const bool valid_batch{ token_id_input.is_array() && !token_id_input.empty()
                && std::all_of(token_id_input.begin(), token_id_input.end(), is_token_array) };
            if (!valid_single_input && !valid_batch)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--embedding-token-ids must be a JSON array of non-negative integers or a batch of such arrays" });
        }
        if (!cfg.llm.embedding_inputs.empty())
        {
            if (contract && contract->batch == internal::Capability::kUnsupported)
            {
                if (cfg.llm.embedding_inputs.size() != 1)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        lmstudio_rest_v0
                            ? "LM Studio REST v0 embeddings accepts one input text; use --prompt or one --embedding-input"
                            : llama_cpp_native_embedding
                                ? "llama.cpp /embedding accepts one input; use --prompt or one --embedding-input"
                                : ollama_legacy_embeddings
                                    ? "Ollama /api/embeddings accepts one input; use --prompt or one --embedding-input"
                                    : "KoboldCpp /api/extra/embeddings accepts one input; use --prompt or one --embedding-input" });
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
        if (!cfg.llm.embedding_token_ids.empty()) body[input_key] = std::move(token_id_input);
        if (!cfg.llm.model.empty() && cfg.llm.backend_name != "text-generation-webui") body["model"] = cfg.llm.model;
        if (!llama_cpp_native_embedding && !ollama_compatible_embeddings && !ollama_legacy_embeddings
            && !lmstudio_rest_v0 && !kc_native_embeddings)
        {
            body["encoding_format"] = "float";
        }
        if (!cfg.llm.embedding_options.empty())
        {
            nlohmann::json extra_options = nlohmann::json::parse(cfg.llm.embedding_options);
            const bool has_input_override{ extra_options.is_object() && extra_options.contains(input_key) };
            const std::string_view other_input_key{ llama_cpp_native_embedding ? "input" : "content" };
            if (!extra_options.is_object() || extra_options.contains("model")
                || (extra_options.contains("input") && !has_input_override)
                || (extra_options.contains("content") && !has_input_override)
                || (has_input_override && !llama_cpp_native_embedding && !llama_cpp_embeddings
                    && !llama_cpp_openai_embeddings && !openai_compatible_embeddings
                    && !ollama_native_embeddings)
                || (has_input_override && kc_native_embeddings)
                || (has_input_override && (!cfg.llm.embedding_inputs.empty() || !cfg.llm.prompt.empty()
                    || !cfg.llm.embedding_token_ids.empty()))
                || (lmstudio_rest_v0 && extra_options.contains("encoding_format")))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    lmstudio_rest_v0
                        ? "--embedding-options for LM Studio REST v0 must be a JSON object without input, model, or encoding_format"
                        : "--embedding-options contains a reserved field or conflicts with the selected input" });
            }
            if (has_input_override)
            {
                if (llama_cpp_native_embedding)
                {
                    body[input_key] = extra_options.at(input_key);
                }
                else if (ollama_native_embeddings)
                {
                    const nlohmann::json& embedding_input{ extra_options.at(input_key) };
                    const auto is_valid_item{ [](const nlohmann::json& item)
                    {
                        if (item.is_string()) return true;
                        if (!item.is_object() || item.empty()) return false;
                        const auto fields{ item.items() };
                        return std::all_of(fields.begin(), fields.end(), [](const auto& field)
                        {
                            return (field.key() == "text" || field.key() == "image" || field.key() == "audio")
                                && field.value().is_string();
                        });
                    } };
                    const bool valid_multimodal_input{ embedding_input.is_string() || (embedding_input.is_array()
                        && !embedding_input.empty() && std::all_of(embedding_input.begin(), embedding_input.end(), is_valid_item)) };
                    if (!valid_multimodal_input)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "Ollama native embedding input must be a string or a non-empty array of strings and text/image/audio objects" });
                    }
                    body[input_key] = embedding_input;
                }
                else
                {
                    const nlohmann::json& embedding_input{ extra_options.at(input_key) };
                    const auto is_valid_content_part = [](const nlohmann::json& part)
                    {
                        return part.is_object() && part.contains("type") && part.at("type").is_string();
                    };
                    const auto is_valid_vllm_message = [&is_valid_content_part](const nlohmann::json& message)
                    {
                        if (!message.is_object() || !message.contains("role") || !message.at("role").is_string()
                            || !message.contains("content")) return false;
                        const nlohmann::json& content{ message.at("content") };
                        return content.is_string() || (content.is_array() && !content.empty()
                            && std::all_of(content.begin(), content.end(), is_valid_content_part));
                    };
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
                    const bool valid_vllm_chat_input{ vllm_openai_embeddings && embedding_input.is_array()
                        && !embedding_input.empty()
                        && std::all_of(embedding_input.begin(), embedding_input.end(), is_valid_vllm_message) };
                    if (!valid_multimodal_input && !valid_vllm_chat_input)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            vllm_openai_embeddings
                                ? "embedding input override must be a non-empty array of vLLM chat messages with a role and string or typed content"
                                : "embedding input override must be a non-empty array of content-part objects" });
                    }
                    body[input_key] = embedding_input;
                }
                extra_options.erase(input_key);
            }
            if (extra_options.contains(other_input_key))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--embedding-options uses the wrong input field for the selected llama.cpp endpoint" });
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
        if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;

        public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
            cfg.backend_connection.host, cfg.backend_connection.port, cfg.llm.embedding_target, body.dump(), std::move(options)) };
        request.content_type = "application/json";
        internal::AddApiHeaders(cfg, request);
        return request;
    }

    std::string CreateEmbeddings(const Config& cfg, const public_api::HttpExecutor& executor)
    {
        const bool lmstudio_rest_v0{ cfg.llm.backend_name == "lm-studio" && cfg.llm.embedding_target == "/api/v0/embeddings" };
        const bool kc_native_embeddings{ cfg.llm.backend_name == "koboldcpp" && cfg.llm.embedding_target == "/api/extra/embeddings" };
        const bool ollama_legacy_embeddings{ cfg.llm.backend_name == "ollama" && cfg.llm.embedding_target == "/api/embeddings" };
        const bool ollama_compatible_embeddings{ (cfg.llm.backend_name == "ollama" || cfg.llm.backend_name == "koboldcpp")
            && cfg.llm.embedding_target == "/api/embed" };
        const bool openai_compatible_embeddings{ ((cfg.llm.backend_name == "ollama" || cfg.llm.backend_name == "koboldcpp")
            && cfg.llm.embedding_target == "/v1/embeddings") || kc_native_embeddings
            || (cfg.llm.backend_name == "vllm" && cfg.llm.embedding_target == "/v1/embeddings") };
        const auto request = internal::BuildEmbeddingRequest(cfg);
        const auto body = nlohmann::json::parse(request.body);
        const public_api::HttpResponseData response{ executor(request) };
        public_api::EnsureSuccess(response);
        if (lmstudio_rest_v0)
        {
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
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
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            const nlohmann::json& request_input{ body.at("input") };
            const bool expects_base64{ body.contains("encoding_format") && body.at("encoding_format") == "base64" };
            const std::size_t expected_count{ request_input.is_string() ? 1
                : request_input.is_array() && !request_input.empty() && request_input.front().is_number_integer() ? 1
                    : request_input.is_array() ? request_input.size() : 0 };
            const bool valid_records{ response_json.is_object() && response_json.contains("object")
                && response_json.at("object") == "list" && response_json.contains("data")
                && response_json.at("data").is_array() && response_json.at("data").size() == expected_count
                && expected_count > 0 && std::all_of(response_json.at("data").begin(), response_json.at("data").end(),
                    [expects_base64](const nlohmann::json& item)
                    {
                        return item.is_object() && item.contains("object") && item.at("object") == "embedding"
                            && item.contains("embedding")
                            && (expects_base64
                                ? item.at("embedding").is_string() && !item.at("embedding").get_ref<const std::string&>().empty()
                                : item.at("embedding").is_array() && !item.at("embedding").empty()
                                    && std::all_of(item.at("embedding").begin(), item.at("embedding").end(),
                                        [](const nlohmann::json& value) { return value.is_number(); }))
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
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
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
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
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
