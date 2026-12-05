#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <ios>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_adapter.hpp"

namespace hermit
{
    namespace llm
    {
        namespace
        {
            std::string OllamaBlobPath(const Config& cfg)
            {
                const std::string& digest{ cfg.ollama.blob_digest };
                if (digest.size() != 71 || digest.substr(0, 7) != "sha256:")
                    throw std::invalid_argument{ "Ollama blob digest must use sha256:<64 hex>" };
                if (!std::all_of(digest.begin() + 7, digest.end(), [](char character)
                    { return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f'); }))
                    throw std::invalid_argument{ "Ollama blob digest must use sha256:<64 hex>" };
                return "/api/blobs/" + digest;
            }

            bool IsNonNegativeInteger(const nlohmann::json& value)
            {
                return value.is_number_unsigned() || (value.is_number_integer() && value.get<std::int64_t>() >= 0);
            }

            bool IsOllamaModelList(const nlohmann::json& response_json, bool running_models)
            {
                return response_json.is_object() && response_json.contains("models") && response_json.at("models").is_array()
                    && std::all_of(response_json.at("models").begin(), response_json.at("models").end(), [running_models](const nlohmann::json& model)
                    {
                        if (!model.is_object() || !model.contains("name") || !model.at("name").is_string()
                            || !model.contains("model") || !model.at("model").is_string()
                            || !model.contains("digest") || !model.at("digest").is_string()
                            || !model.contains("size") || !IsNonNegativeInteger(model.at("size"))
                            || !model.contains("details") || !model.at("details").is_object()
                            || (!running_models && (!model.contains("modified_at") || !model.at("modified_at").is_string())))
                        {
                            return false;
                        }
                        if (running_models)
                        {
                            return (!model.contains("expires_at") || model.at("expires_at").is_string())
                                && (!model.contains("size_vram") || IsNonNegativeInteger(model.at("size_vram")))
                                && (!model.contains("context_length") || IsNonNegativeInteger(model.at("context_length")));
                        }
                        return true;
                    });
            }

            bool IsOllamaThinkingDescriptor(const nlohmann::json& thinking)
            {
                if (!thinking.is_object() || !thinking.contains("values") || !thinking.at("values").is_array()
                    || thinking.at("values").empty() || !thinking.contains("default"))
                {
                    return false;
                }
                const nlohmann::json& values{ thinking.at("values") };
                for (std::size_t index{}; index < values.size(); ++index)
                {
                    const nlohmann::json& value{ values.at(index) };
                    if (!value.is_boolean() && (!value.is_string() || value.get_ref<const std::string&>().empty())) return false;
                    if (std::find(values.begin(), values.begin() + index, value) != values.begin() + index) return false;
                }
                const nlohmann::json& default_value{ thinking.at("default") };
                return (default_value.is_boolean() || default_value.is_string())
                    && std::find(values.begin(), values.end(), default_value) != values.end();
            }

            bool IsOllamaModelRecommendations(const nlohmann::json& response_json)
            {
                if (!response_json.is_object() || !response_json.contains("recommendations")
                    || !response_json.at("recommendations").is_array())
                {
                    return false;
                }
                const auto valid_recommendation{ [](const nlohmann::json& recommendation)
                {
                    return recommendation.is_object() && recommendation.contains("model")
                        && recommendation.at("model").is_string()
                        && !recommendation.at("model").get_ref<const std::string&>().empty()
                        && recommendation.contains("description") && recommendation.at("description").is_string()
                        && (!recommendation.contains("context_length") || IsNonNegativeInteger(recommendation.at("context_length")))
                        && (!recommendation.contains("max_output_tokens") || IsNonNegativeInteger(recommendation.at("max_output_tokens")))
                        && (!recommendation.contains("vram_bytes") || IsNonNegativeInteger(recommendation.at("vram_bytes")))
                        && (!recommendation.contains("required_plan") || recommendation.at("required_plan").is_string())
                        && (!recommendation.contains("thinking") || IsOllamaThinkingDescriptor(recommendation.at("thinking")));
                } };
                if (!std::all_of(response_json.at("recommendations").begin(), response_json.at("recommendations").end(), valid_recommendation))
                {
                    return false;
                }
                if (!response_json.contains("mappings")) return true;
                const nlohmann::json& mappings{ response_json.at("mappings") };
                return mappings.is_object() && std::all_of(mappings.begin(), mappings.end(), [](const nlohmann::json& mapping)
                {
                    return mapping.is_object() && mapping.contains("model") && mapping.at("model").is_string()
                        && !mapping.at("model").get_ref<const std::string&>().empty()
                        && (!mapping.contains("required_plan") || mapping.at("required_plan").is_string());
                });
            }

            void EnsureOllamaModelActionSucceeded(const public_api::HttpResponseData& response, std::string_view action)
            {
                public_api::EnsureSuccess(response);
                if (action == "delete" && response.body.empty()) return;
                if (response.body.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama model action response must contain status records" });
                }

                std::vector<nlohmann::json> records;
                try
                {
                    const nlohmann::json response_json = nlohmann::json::parse(response.body);
                    records.push_back(response_json);
                }
                catch (const nlohmann::json::exception&)
                {
                    std::size_t line_start{};
                    while (line_start < response.body.size())
                    {
                        const std::size_t line_end{ response.body.find('\n', line_start) };
                        const std::size_t line_size{ (line_end == std::string::npos ? response.body.size() : line_end) - line_start };
                        std::string_view line{ response.body.data() + line_start, line_size };
                        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
                        if (!line.empty())
                        {
                            try
                            {
                                records.push_back(nlohmann::json::parse(line));
                            }
                            catch (const nlohmann::json::exception&)
                            {
                                hermit::ThrowException(CommandLineException{} << error_info::Description{
                                    "Ollama model action response must contain JSON status records" });
                            }
                        }
                        if (line_end == std::string::npos) break;
                        line_start = line_end + 1;
                    }
                }

                const bool streaming_action{ action == "create" || action == "pull" || action == "push" };
                const bool valid_records{ !records.empty() && (streaming_action || records.size() == 1)
                    && std::all_of(records.begin(), records.end(), [](const nlohmann::json& record)
                    {
                        return record.is_object() && record.contains("status") && record.at("status").is_string()
                            && !record.at("status").get_ref<const std::string&>().empty()
                            && (!record.contains("digest") || record.at("digest").is_string())
                            && (!record.contains("total") || IsNonNegativeInteger(record.at("total")))
                            && (!record.contains("completed") || IsNonNegativeInteger(record.at("completed")));
                    })
                    && records.back().at("status") == "success"
                    && std::none_of(records.begin(), records.end() - 1, [](const nlohmann::json& record)
                        { return record.at("status") == "success"; }) };
                if (!valid_records)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama model action response must contain valid progress records ending in status=success" });
                }
            }

            void EnsureLlamaCppModelActionSucceeded(const public_api::HttpResponseData& response, std::string_view action)
            {
                public_api::EnsureSuccess(response);
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("success") || !response_json.at("success").is_boolean()
                    || !response_json.at("success").get<bool>())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp router model " + std::string{ action } + " response must contain success=true" });
                }
            }
        }

        std::string ListModels(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            const std::string& auth_key{ cfg.llm.backend_name == "text-generation-webui" && !cfg.tg.admin_api_key.empty()
                ? cfg.tg.admin_api_key : cfg.backend_connection.api_key };
            if (!auth_key.empty()) options.authorization = "Bearer " + auth_key;

            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, cfg.llm.models_target, {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (cfg.llm.backend_name == "text-generation-webui")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("model_names") || !response_json.at("model_names").is_array()
                    || !std::all_of(response_json.at("model_names").begin(), response_json.at("model_names").end(), [](const nlohmann::json& name)
                    {
                        return name.is_string();
                    }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Text Generation Web UI model list response must contain string model_names" });
                }
            }
            else if (cfg.llm.backend_name == "ollama" && cfg.llm.models_target == "/api/tags")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!IsOllamaModelList(response_json, false))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama /api/tags response must contain model records with name, model, digest, size, and details" });
                }
            }
            else if (cfg.llm.backend_name == "koboldcpp" && cfg.llm.models_target == "/api/tags")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("models") || !response_json.at("models").is_array()
                    || !std::all_of(response_json.at("models").begin(), response_json.at("models").end(), [](const nlohmann::json& model)
                        { return model.is_object(); }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp Ollama /api/tags response must contain a models array of objects" });
                }
            }
            else if (cfg.llm.backend_name == "lm-studio" && cfg.llm.models_target == "/api/v0/models")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("object")
                    || response_json.at("object") != "list" || !response_json.contains("data")
                    || !response_json.at("data").is_array()
                    || !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& model)
                    {
                        return model.is_object() && model.contains("id") && model.at("id").is_string()
                            && model.contains("type") && model.at("type").is_string()
                            && model.contains("publisher") && model.at("publisher").is_string()
                            && model.contains("arch") && model.at("arch").is_string()
                            && model.contains("compatibility_type") && model.at("compatibility_type").is_string()
                            && model.contains("quantization") && model.at("quantization").is_string()
                            && model.contains("state") && model.at("state").is_string()
                            && model.contains("max_context_length") && model.at("max_context_length").is_number();
                    }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio REST v0 model list response must contain a list of model records with the documented fields" });
                }
            }
            else if (cfg.llm.backend_name == "llama-cpp"
                && cfg.llm.models_target.starts_with("/models")
                && (cfg.llm.models_target.size() == 7 || cfg.llm.models_target[7] == '?'))
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("data") || !response_json.at("data").is_array()
                    || !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& model)
                    {
                        return model.is_object() && model.contains("id") && model.at("id").is_string();
                    }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp router model list response must contain data with string model IDs" });
                }
            }
            else if (cfg.llm.backend_name == "llama-cpp"
                && cfg.llm.models_target.starts_with("/v1/models")
                && (cfg.llm.models_target.size() == 10 || cfg.llm.models_target[10] == '?'))
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("object") || response_json.at("object") != "list"
                    || !response_json.contains("data") || !response_json.at("data").is_array()
                    || !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& model)
                    {
                        return model.is_object() && model.contains("id") && model.at("id").is_string();
                    }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp OpenAI-compatible model list response must contain a list with string model IDs" });
                }
            }
            return response.body;
        }

        std::string ListVllmLoras(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/models", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("object") || response_json.at("object") != "list"
                || !response_json.contains("data") || !response_json.at("data").is_array()
                || !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& model)
                    { return model.is_object() && model.contains("id") && model.at("id").is_string(); }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM LoRA model list response must contain a list of models with string IDs" });
            }
            return response.body;
        }

        std::string ManageVllmLora(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.model_action_options);
            const bool is_sagemaker{ cfg.llm.model_action == "sagemaker-load" || cfg.llm.model_action == "sagemaker-unload" };
            const bool is_load{ cfg.llm.model_action == "load" || cfg.llm.model_action == "sagemaker-load" };
            const bool valid_action{ is_load || cfg.llm.model_action == "unload" || cfg.llm.model_action == "sagemaker-unload" };
            const std::string name_key{ "lora_name" };
            const std::string path_key{ "lora_path" };
            if (!valid_action
                || !body.is_object() || !body.contains(name_key) || !body.at(name_key).is_string()
                || body.at(name_key).get_ref<const std::string&>().empty()
                || (is_load && (!body.contains(path_key) || !body.at(path_key).is_string()
                    || body.at(path_key).get_ref<const std::string&>().empty()))
                || (body.contains("load_inplace") && !body.at("load_inplace").is_boolean())
                || (body.contains("is_3d_lora_weight") && !body.at("is_3d_lora_weight").is_boolean()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM LoRA load requires a non-empty adapter name and path; unload requires a non-empty adapter name; optional flags must be boolean" });
            }

            std::string target;
            nlohmann::json request_body;
            if (is_sagemaker)
            {
                if (is_load)
                {
                    target = "/adapters";
                    request_body = { { "name", body.at(name_key) }, { "src", body.at(path_key) } };
                    for (const std::string_view option : { "load_inplace", "is_3d_lora_weight" })
                    {
                        if (body.contains(option)) request_body[option] = body.at(option);
                    }
                }
                else
                {
                    boost::urls::url adapter_target{ "/adapters" };
                    adapter_target.segments().push_back(body.at(name_key).get_ref<const std::string&>());
                    target = adapter_target.encoded_target();
                }
            }
            else
            {
                target = is_load ? "/v1/load_lora_adapter" : "/v1/unload_lora_adapter";
                request_body = body;
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, is_sagemaker && !is_load ? std::string{} : request_body.dump(), std::move(options)) };
            request.method = is_load || !is_sagemaker ? public_api::HttpMethod::kPost : public_api::HttpMethod::kDelete;
            if (is_load) request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
if (cfg.llm.backend_name == "ollama" && cfg.ollama.running_models_target == "/api/ps")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!IsOllamaModelList(response_json, true))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama /api/ps response must contain running model records with name, model, digest, size, and details" });
                }
            }
            return response.body;
        }

        std::string ListLlamaCppLoras(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            boost::urls::url target{ "/lora-adapters" };
            if (!cfg.llm.model.empty()) target.params().set("model", cfg.llm.model);
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target.encoded_target(), {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json adapters = nlohmann::json::parse(response.body);
            if (!adapters.is_array() || !std::all_of(adapters.begin(), adapters.end(), [](const nlohmann::json& adapter)
                {
                    return adapter.is_object() && adapter.contains("id")
                        && ((adapter.at("id").is_number_unsigned())
                            || (adapter.at("id").is_number_integer() && adapter.at("id").get<int64_t>() >= 0))
                        && adapter.contains("path") && adapter.at("path").is_string()
                        && adapter.contains("scale") && adapter.at("scale").is_number()
                        && (!adapter.contains("task_name") || adapter.at("task_name").is_string())
                        && (!adapter.contains("prompt_prefix") || adapter.at("prompt_prefix").is_string())
                        && (!adapter.contains("alora_invocation_string") || adapter.at("alora_invocation_string").is_string())
                        && (!adapter.contains("alora_invocation_tokens") || adapter.at("alora_invocation_tokens").is_array());
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp LoRA list response must be an array of adapters with non-negative integer id, string path, and numeric scale" });
            }
            return response.body;
        }

        std::string SetLlamaCppLoras(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json adapters = nlohmann::json::parse(cfg.llm.api_options);
            if (!adapters.is_array() || !std::all_of(adapters.begin(), adapters.end(), [](const nlohmann::json& adapter)
                {
                    return adapter.is_object() && adapter.contains("id")
                        && ((adapter.at("id").is_number_unsigned())
                            || (adapter.at("id").is_number_integer() && adapter.at("id").get<int64_t>() >= 0))
                        && adapter.contains("scale") && adapter.at("scale").is_number();
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp LoRA settings must be an array of {id: non-negative integer, scale: number} objects" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/lora-adapters", adapters.dump(), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("success") || !response_json.at("success").is_boolean()
                || !response_json.at("success").get<bool>())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp LoRA update response must contain success=true" });
            }
            return response.body;
        }

        std::string ListOpenaiModels(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/v1/models", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            const bool requires_complete_model_records{ cfg.llm.backend_name == "text-generation-webui" || cfg.llm.backend_name == "ollama" };
            if (!response_json.is_object() || response_json.value("object", std::string{}) != "list"
                || !response_json.contains("data") || !response_json.at("data").is_array()
                || !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& model)
                {
                    return model.is_object() && model.contains("id") && model.at("id").is_string() && !model.at("id").get<std::string>().empty()
                        && (!model.contains("object") || model.at("object").is_string());
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible model list response must contain a list object with string model IDs" });
            }
            if (requires_complete_model_records && !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& model)
                {
                    return model.contains("object") && model.at("object").is_string()
                        && model.contains("created") && model.at("created").is_number_integer()
                        && model.contains("owned_by") && model.at("owned_by").is_string();
                }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible model entries must contain object, integer created, and string owned_by fields" });
            }
            return response.body;
        }

        std::string GetOpenaiModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.model.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible model lookup requires --model" });
            }
            boost::urls::url target{};
            target.set_path("/");
            target.segments().push_back("v1");
            target.segments().push_back("models");
            target.segments().push_back(cfg.llm.model);
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target.encoded_path(), {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json model = nlohmann::json::parse(response.body);
            if (!model.is_object() || model.value("id", std::string{}) != cfg.llm.model
                || model.value("object", std::string{}) != "model" || !model.contains("created")
                || !model.at("created").is_number_integer() || !model.contains("owned_by")
                || !model.at("owned_by").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenAI-compatible model detail must contain matching id, object=model, integer created, and string owned_by" });
            }
            return response.body;
        }

        std::string GetKcInfo(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            static const std::map<std::string, std::string> targets{
                { "info", "/api/extra/version" }, { "model", "/api/v1/model" },
                { "max-length", "/api/v1/config/max_length" }, { "max-context-length", "/api/v1/config/max_context_length" },
                { "soft-prompt", "/api/v1/config/soft_prompt" }, { "soft-prompts-list", "/api/v1/config/soft_prompts_list" },
                { "version", "/api/v1/info/version" }, { "true-max-context-length", "/api/extra/true_max_context_length" },
                { "performance", "/api/extra/perf" }, { "preloadstory", "/api/extra/preloadstory" }
            };
            const auto target{ targets.find(cfg.llm.model_action) };
            if (target == targets.end())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Unsupported KoboldCpp info action" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target->second, {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return response.body;
        }

        std::string ReloadKcConfig(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.kc.config_filename.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp config reload requires --koboldcpp-config-filename" });
            }
            nlohmann::json body{ { "filename", cfg.kc.config_filename } };
            if (!cfg.llm.model_action_options.empty())
            {
                const nlohmann::json model_options = nlohmann::json::parse(cfg.llm.model_action_options);
                if (!model_options.is_object() || model_options.size() != 1 || !model_options.contains("baseconfig")
                    || !model_options.at("baseconfig").is_string() || model_options.at("baseconfig").get<std::string>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp reload-config options must be an object containing only a non-empty baseconfig string" });
                }
                body["baseconfig"] = model_options.at("baseconfig");
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/api/admin/reload_config", body.dump(), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("success") || !response_json.at("success").is_boolean()
                || !response_json.at("success").get<bool>())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp /api/admin/reload_config response must contain success=true" });
            }
            return response.body;
        }

        std::string ListKcAdminOptions(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.backend_connection.api_key.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp Admin option listing requires --api-key" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/api/admin/list_options", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_array() || !std::all_of(response_json.begin(), response_json.end(), [](const nlohmann::json& option)
                { return option.is_string() && !option.get_ref<const std::string&>().empty(); }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp /api/admin/list_options response must be an array of non-empty filename strings" });
            }
            return response.body;
        }

        std::string ManageKcAdminState(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.backend_connection.api_key.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp Admin state operation requires --api-key" });
            }
            std::string target;
            std::string request_body;
            if (cfg.llm.model_action == "check")
            {
                target = "/api/admin/check_state";
            }
            else if (cfg.llm.model_action == "save" || cfg.llm.model_action == "load")
            {
                target = cfg.llm.model_action == "save" ? "/api/admin/save_state" : "/api/admin/load_state";
                const nlohmann::json body = nlohmann::json::parse(cfg.llm.api_options);
                if (!body.is_object() || body.size() != 1 || !body.contains("slot") || !body.at("slot").is_number_integer()
                    || (body.at("slot").is_number_integer() && !body.at("slot").is_number_unsigned()
                        && body.at("slot").get<std::int64_t>() < 0))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp Admin state save/load requires --request-json with one non-negative integer slot" });
                }
                request_body = body.dump();
            }
            else if (cfg.llm.model_action == "clear")
            {
                target = "/api/admin/clear_state";
            }
            else
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp Admin state action must be check, save, load, or clear" });
            }
            if ((cfg.llm.model_action == "check" || cfg.llm.model_action == "clear") && !cfg.llm.api_options.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp Admin state check/clear does not accept request options" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, request_body, std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("success") || !response_json.at("success").is_boolean()
                || !response_json.at("success").get<bool>())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp Admin state response must contain success=true" });
            }
            auto optional_number{ [&response_json](std::string_view key)
            {
                return !response_json.contains(std::string{ key }) || response_json.at(std::string{ key }).is_number();
            } };
            if (!optional_number("new_state_size") || !optional_number("new_tokens"))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "KoboldCpp Admin state response size and token fields must be numbers" });
            }
            if (response_json.contains("old_states"))
            {
                const nlohmann::json& old_states{ response_json.at("old_states") };
                if (!old_states.is_array() || !std::all_of(old_states.begin(), old_states.end(), [](const nlohmann::json& state)
                    {
                        return state.is_object() && (!state.contains("tokens") || state.at("tokens").is_number())
                            && (!state.contains("size") || state.at("size").is_number());
                    }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp Admin check_state old_states must be an array of objects with numeric token/size fields" });
                }
            }
            return response.body;
        }

        std::string ListRunningModels(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, cfg.ollama.running_models_target, {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (cfg.llm.backend_name == "koboldcpp" && cfg.ollama.running_models_target == "/api/ps")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object() || !response_json.contains("models") || !response_json.at("models").is_array()
                    || !std::all_of(response_json.at("models").begin(), response_json.at("models").end(), [](const nlohmann::json& model)
                        { return model.is_object(); }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp Ollama /api/ps response must contain a models array of objects" });
                }
            }
            if (cfg.llm.backend_name == "ollama" && cfg.ollama.running_models_target == "/api/ps")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!IsOllamaModelList(response_json, true))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama /api/ps response must contain running model records with name, model, digest, size, and details" });
                }
            }
            return response.body;
        }

        std::string GetOllamaVersion(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/api/version", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("version") || !response_json.at("version").is_string()
                || response_json.at("version").get_ref<const std::string&>().empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama /api/version response must contain a non-empty version string" });
            }
            return response.body;
        }

        std::string CheckOllamaBlob(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const filesystem::FileReader reader{ [](const std::filesystem::path&, std::ios_base::openmode)
                { return std::string{}; } };
            public_api::HttpRequestData request{ internal::BuildApiRequestData(
                cfg, reader, "HEAD", OllamaBlobPath(cfg), {}, false) };
            request.options.authorization.reset();
            const public_api::HttpResponseData response{ executor(request) };
            if (response.status_code == 404) return R"({"exists":false})";
            public_api::EnsureSuccess(response);
            if (response.status_code != 200)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama blob existence check must return HTTP 200 or 404" });
            return R"({"exists":true})";
        }

        std::string CreateOllamaBlob(const Config& cfg, const public_api::HttpExecutor& executor,
            const filesystem::FileReader& reader)
        {
            public_api::HttpRequestData request{ internal::BuildApiRequestData(
                cfg, reader, "POST", OllamaBlobPath(cfg), "application/octet-stream", false) };
            request.options.authorization.reset();
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (response.status_code == 200) return "exists";
            if (response.status_code != 201)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama blob creation must return HTTP 200 or 201" });
            return "created";
        }

        std::string GetOllamaCloudStatus(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/api/status", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            const bool valid_source{ response_json.is_object() && response_json.contains("cloud")
                && response_json.at("cloud").is_object() && response_json.at("cloud").contains("disabled")
                && response_json.at("cloud").at("disabled").is_boolean() && response_json.at("cloud").contains("source")
                && response_json.at("cloud").at("source").is_string()
                && (response_json.at("cloud").at("source") == "none" || response_json.at("cloud").at("source") == "env"
                    || response_json.at("cloud").at("source") == "config" || response_json.at("cloud").at("source") == "both") };
            if (!valid_source)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama /api/status response must contain cloud.disabled and a valid cloud.source" });
            }
            return response.body;
        }

        std::string ListOllamaModelRecommendations(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/api/experimental/model-recommendations", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!IsOllamaModelRecommendations(response_json))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "Ollama model recommendations response must contain valid recommendations and optional mappings" });
            }
            return response.body;
        }

        std::string ShowModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.model.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "models show requires --llm.model" });
            }
            if (cfg.llm.backend_name == "lm-studio")
            {
                if (!cfg.ollama.model_info_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio models show does not accept --ollama-model-info-json" });
                }
                if (cfg.llm.model == "." || cfg.llm.model == "..")
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio model ID must not be a dot path segment" });
                }
                boost::urls::url url{};
                url.set_path("/");
                url.segments().push_back("api");
                url.segments().push_back("v0");
                url.segments().push_back("models");
                url.segments().push_back(cfg.llm.model);
                public_api::HttpTransportOptions options;
                options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
                options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
                if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
                public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                    cfg.backend_connection.host, cfg.backend_connection.port, url.encoded_path(), {}, std::move(options)) };
                request.method = public_api::HttpMethod::kGet;
                const public_api::HttpResponseData response{ executor(request) };
                public_api::EnsureSuccess(response);
                const nlohmann::json model = nlohmann::json::parse(response.body);
                if (!model.is_object() || !model.contains("id") || !model.at("id").is_string()
                    || !model.contains("type") || !model.at("type").is_string()
                    || !model.contains("publisher") || !model.at("publisher").is_string()
                    || !model.contains("arch") || !model.at("arch").is_string()
                    || !model.contains("compatibility_type") || !model.at("compatibility_type").is_string()
                    || !model.contains("quantization") || !model.at("quantization").is_string()
                    || !model.contains("state") || !model.at("state").is_string()
                    || !model.contains("max_context_length") || !model.at("max_context_length").is_number())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio REST v0 model response must contain the documented model fields" });
                }
                return response.body;
            }
            nlohmann::json body{ { "model", cfg.llm.model } };
            if (!cfg.ollama.model_info_options.empty())
            {
                const nlohmann::json extra_options = nlohmann::json::parse(cfg.ollama.model_info_options);
                if (!extra_options.is_object() || extra_options.contains("model"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "--llm.model-info-options must be a JSON object without the reserved model field" });
                }
                body.update(extra_options);
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            const public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, cfg.ollama.model_info_target, body.dump(), std::move(options)) };
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (cfg.llm.backend_name == "koboldcpp" && cfg.ollama.model_info_target == "/api/show")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                if (!response_json.is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp Ollama /api/show response must be an object" });
                }
            }
            else if (cfg.llm.backend_name == "ollama")
            {
                const nlohmann::json response_json = nlohmann::json::parse(response.body);
                const bool valid_optional_fields{ (!response_json.contains("parameters") || response_json.at("parameters").is_string())
                    && (!response_json.contains("license") || response_json.at("license").is_string())
                    && (!response_json.contains("modified_at") || response_json.at("modified_at").is_string())
                    && (!response_json.contains("capabilities") || (response_json.at("capabilities").is_array()
                        && std::all_of(response_json.at("capabilities").begin(), response_json.at("capabilities").end(),
                            [](const nlohmann::json& capability) { return capability.is_string(); })))
                    && (!response_json.contains("details") || response_json.at("details").is_object())
                    && (!response_json.contains("model_info") || response_json.at("model_info").is_object())
                    && (!response_json.contains("template") || response_json.at("template").is_string())
                    && (!response_json.contains("renderer") || response_json.at("renderer").is_string())
                    && (!response_json.contains("parser") || response_json.at("parser").is_string()) };
                if (!response_json.is_object() || !valid_optional_fields)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama /api/show response must be an object with correctly typed model metadata" });
                }
            }
            return response.body;
        }

        std::string ManageOllamaModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.model_action_options);
            if (!body.is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--llm.model-action-options must be a JSON object" });
            }

            auto require_string = [&body](std::string_view key)
            {
                if (!body.contains(key) || !body.at(key).is_string() || body.at(key).get<std::string>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        std::string{ "model-action-options requires a non-empty string field: " } + std::string{ key } });
                }
            };

            public_api::HttpRequestData request;
            if (cfg.llm.model_action == "create")
            {
                require_string("model");
                request = public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port, "/api/create", body.dump());
            }
            else if (cfg.llm.model_action == "copy")
            {
                require_string("source");
                require_string("destination");
                request = public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port, "/api/copy", body.dump());
            }
            else if (cfg.llm.model_action == "delete")
            {
                require_string("model");
                request = public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port, "/api/delete", body.dump());
                request.method = public_api::HttpMethod::kDelete;
            }
            else if (cfg.llm.model_action == "pull" || cfg.llm.model_action == "push")
            {
                require_string("model");
                const std::string target{ cfg.ollama.model_action_target.empty()
                    ? cfg.llm.model_action == "pull" ? "/api/pull" : "/api/push"
                    : cfg.ollama.model_action_target };
                request = public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump());
            }
            else
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "unsupported Ollama model action: " + cfg.llm.model_action });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            request.options = std::move(options);
            const public_api::HttpResponseData response{ executor(request) };
            EnsureOllamaModelActionSucceeded(response, cfg.llm.model_action);
            return response.body;
        }

        std::string ManageLmstudioModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            nlohmann::json body = nlohmann::json::parse(cfg.llm.model_action_options);
            if (!body.is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--llm.model-action-options must be a JSON object" });
            }

            public_api::HttpRequestData request;
            if (cfg.llm.model_action == "load" || cfg.llm.model_action == "download")
            {
                if (!body.contains("model") || !body.at("model").is_string() || body.at("model").get<std::string>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio model load/download options require a non-empty model field" });
                }
                request = public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
                    cfg.llm.model_action == "load" ? "/api/v1/models/load" : "/api/v1/models/download", body.dump());
            }
            else if (cfg.llm.model_action == "unload")
            {
                if (!body.contains("instance_id") || !body.at("instance_id").is_string()
                    || body.at("instance_id").get<std::string>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio model unload options require a non-empty instance_id field" });
                }
                request = public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
                    "/api/v1/models/unload", body.dump());
            }
            else if (cfg.llm.model_action == "download-status")
            {
                if (!body.contains("job_id") || !body.at("job_id").is_string()
                    || body.at("job_id").get<std::string>().empty() || body.size() != 1)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio download-status options require only a non-empty job_id field" });
                }
                const std::string job_id{ body.at("job_id").get<std::string>() };
                if (job_id == "." || job_id == "..")
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio download-status job_id must not be a dot path segment" });
                }
                boost::urls::url url{};
                url.set_path("/");
                url.segments().push_back("api");
                url.segments().push_back("v1");
                url.segments().push_back("models");
                url.segments().push_back("download");
                url.segments().push_back("status");
                url.segments().push_back(job_id);
                request = public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port, url.encoded_path(), {});
                request.method = public_api::HttpMethod::kGet;
            }
            else
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "unsupported LM Studio model action: " + cfg.llm.model_action });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            request.options = std::move(options);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return response.body;
        }

        std::string ManageLlamaCppModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if ((cfg.llm.model_action != "load" && cfg.llm.model_action != "unload") || cfg.llm.model.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp router model action must be load or unload and requires --model" });
            }
            const std::string target{ cfg.llm.model_action == "load" ? "/models/load" : "/models/unload" };
            const nlohmann::json body{ { "model", cfg.llm.model } };
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target, body.dump(), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            EnsureLlamaCppModelActionSucceeded(response, cfg.llm.model_action);
            return response.body;
        }

        std::string DownloadLlamaCppModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.model_action != "download" || !cfg.llm.model.empty() || cfg.llm.model_action_options.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp model download requires JSON model action options and does not accept --model" });
            }
            const nlohmann::json body = nlohmann::json::parse(cfg.llm.model_action_options);
            const std::vector<std::string_view> sidecar_kinds{ "mmproj", "mtp", "dflash", "eagle3", "dspark" };
            if (!body.is_object() || !body.contains("model") || !body.at("model").is_string()
                || body.at("model").get_ref<const std::string&>().empty()
                || (body.contains("sidecars") && (!body.at("sidecars").is_array()
                    || !std::all_of(body.at("sidecars").begin(), body.at("sidecars").end(), [&](const nlohmann::json& sidecar)
                    {
                        return sidecar.is_string() && std::find(sidecar_kinds.begin(), sidecar_kinds.end(), sidecar.get_ref<const std::string&>())
                            != sidecar_kinds.end();
                    }))))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp model download options must contain a model string and optional supported sidecars array" });
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/models", body.dump(), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            EnsureLlamaCppModelActionSucceeded(response, cfg.llm.model_action);
            return response.body;
        }

        std::string DeleteLlamaCppModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.model_action != "delete" || cfg.llm.model.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp model delete requires --model" });
            }
            boost::urls::url target{ "/models" };
            target.params().set("model", cfg.llm.model);
            if (!cfg.llm.model_action_options.empty())
            {
                const nlohmann::json options_json = nlohmann::json::parse(cfg.llm.model_action_options);
                if (!options_json.is_object() || options_json.size() != 1 || !options_json.contains("sidecar")
                    || !options_json.at("sidecar").is_string())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp model delete options may contain only a sidecar string" });
                }
                const std::string& sidecar{ options_json.at("sidecar").get_ref<const std::string&>() };
                const std::vector<std::string_view> sidecar_kinds{ "mmproj", "mtp", "dflash", "eagle3", "dspark" };
                if (std::find(sidecar_kinds.begin(), sidecar_kinds.end(), sidecar) == sidecar_kinds.end())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp model delete sidecar must be mmproj, mtp, dflash, eagle3, or dspark" });
                }
                target.params().set("sidecar", sidecar);
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target.encoded_target(), {}, std::move(options)) };
            request.method = public_api::HttpMethod::kDelete;
            const public_api::HttpResponseData response{ executor(request) };
            EnsureLlamaCppModelActionSucceeded(response, cfg.llm.model_action);
            return response.body;
        }

        std::string GetLlamaCppSlots(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            boost::urls::url target{ "/slots" };
            if (cfg.llama_cpp.fail_on_no_slot) target.params().set("fail_on_no_slot", "1");
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target.encoded_target(), {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_array()
                || std::any_of(response_json.begin(), response_json.end(), [](const nlohmann::json& slot)
                    {
                        return !slot.is_object() || !slot.contains("id") || !slot.at("id").is_number_integer()
                            || slot.at("id") < 0 || !slot.contains("is_processing") || !slot.at("is_processing").is_boolean();
                    }))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp slots response must be an array of records with non-negative id and boolean is_processing" });
            }
            return response.body;
        }

        std::string ManageLlamaCppSlot(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const bool is_save{ cfg.llm.model_action == "save" };
            const bool is_restore{ cfg.llm.model_action == "restore" };
            const bool is_erase{ cfg.llm.model_action == "erase" };
            if (cfg.llama_cpp.slot_id < 0 || (!is_save && !is_restore && !is_erase)
                || ((is_save || is_restore) && cfg.llama_cpp.slot_cache_file.empty()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp slot-cache requires a non-negative slot ID, save/restore/erase action, and a filename for save or restore" });
            }

            boost::urls::url target{ "/slots/" + std::to_string(cfg.llama_cpp.slot_id) };
            target.params().set("action", cfg.llm.model_action);
            nlohmann::json body = nlohmann::json::object();
            if (!cfg.llm.model.empty()) body["model"] = cfg.llm.model;
            if (is_save || is_restore) body["filename"] = cfg.llama_cpp.slot_cache_file;

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, target.encoded_target(), body.dump(), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            const bool has_slot_id{ response_json.is_object() && response_json.contains("id_slot")
                && response_json.at("id_slot").is_number_integer()
                && response_json.at("id_slot") == cfg.llama_cpp.slot_id };
            const std::string count_field{ is_save ? "n_saved" : is_restore ? "n_restored" : "n_erased" };
            const bool has_count{ response_json.is_object() && response_json.contains(count_field)
                && response_json.at(count_field).is_number_integer() && response_json.at(count_field).get<int64_t>() >= 0 };
            const bool has_io_count{ response_json.is_object() && response_json.contains(is_save ? "n_written" : "n_read")
                && response_json.at(is_save ? "n_written" : "n_read").is_number_integer()
                && response_json.at(is_save ? "n_written" : "n_read").get<int64_t>() >= 0 };
            const bool has_filename{ is_erase || (response_json.is_object() && response_json.contains("filename")
                && response_json.at("filename").is_string()
                && response_json.at("filename").get_ref<const std::string&>() == cfg.llama_cpp.slot_cache_file) };
            if (!has_slot_id || !has_count || ((is_save || is_restore) && (!has_io_count || !has_filename)))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp slot-cache response must contain the requested id_slot and non-negative action counters; save/restore also require the requested filename" });
            }
            if ((is_save || is_restore) && response_json.contains("timings")
                && (!response_json.at("timings").is_object() || !response_json.at("timings").contains(is_save ? "save_ms" : "restore_ms")
                    || !response_json.at("timings").at(is_save ? "save_ms" : "restore_ms").is_number()))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp slot-cache timings must contain numeric save_ms or restore_ms when present" });
            }
            return response.body;
        }

        std::string GetLlamaCppMetrics(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            boost::urls::url metrics_url{ "/metrics" };
            if (!cfg.llm.model.empty()) metrics_url.params().set("model", cfg.llm.model);

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, metrics_url.encoded_target(), {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (response.body.empty() || response.body.find("# TYPE llamacpp:") == std::string::npos
                || response.body.find("llamacpp:") == std::string::npos)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp metrics response must contain Prometheus llamacpp metric records" });
            }
            return response.body;
        }

        std::string GetLlamaCppProperties(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            boost::urls::url properties_url{ "/props" };
            if (!cfg.llm.model.empty()) properties_url.params().set("model", cfg.llm.model);

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, properties_url.encoded_target(), {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("default_generation_settings")
                || !response_json.at("default_generation_settings").is_object()
                || !response_json.contains("total_slots") || !response_json.at("total_slots").is_number_unsigned()
                || !response_json.contains("modalities") || !response_json.at("modalities").is_object()
                || !response_json.contains("is_sleeping") || !response_json.at("is_sleeping").is_boolean())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp properties response must contain generation settings, total_slots, modalities, and is_sleeping" });
            }
            return response.body;
        }

        std::string CreateLlamaCppApplyTemplate(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json request_json = nlohmann::json::parse(cfg.llm.api_options);
            if (!request_json.is_object() || !request_json.contains("messages") || !request_json.at("messages").is_array())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp apply-template request must contain a messages array" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, "/apply-template", cfg.llm.api_options, std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            if (!response_json.is_object() || !response_json.contains("prompt") || !response_json.at("prompt").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp apply-template response must contain a string prompt" });
            }
            return response.body;
        }
    } // namespace llm
} // namespace hermit
