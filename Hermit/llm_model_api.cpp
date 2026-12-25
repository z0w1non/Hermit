#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "backend_operation_contract.hpp"
#include "model_action_json_internal.hpp"
#include "json_object_keys_internal.hpp"
#include "config.hpp"
#include "errors.hpp"
#include "generation_json_internal.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "path_segment_internal.hpp"
#include "thinking_descriptor_internal.hpp"
#include "public_http_api.hpp"

namespace hermit
{
    namespace llm
    {
        namespace
        {

            bool IsNonNegativeInteger(const nlohmann::json& value)
            {
                return value.is_number_unsigned() || (value.is_number_integer() && value.get<std::int64_t>() >= 0);
            }

            using internal::IsOllamaThinkingDescriptor;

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

            bool IsOptionalNullableString(const nlohmann::json& object, const char* key)
            {
                return !object.contains(key) || object.at(key).is_null() || object.at(key).is_string();
            }

            bool IsNumberField(const nlohmann::json& object, const char* key)
            {
                return object.contains(key) && object.at(key).is_number();
            }

            bool IsStringArray(const nlohmann::json& value)
            {
                return value.is_array() && std::all_of(value.begin(), value.end(), [](const nlohmann::json& item)
                {
                    return item.is_string();
                });
            }

            bool IsLmStudioReasoning(const nlohmann::json& reasoning)
            {
                if (!reasoning.is_object() || !reasoning.contains("allowed_options")
                    || !IsStringArray(reasoning.at("allowed_options")) || !reasoning.contains("default")
                    || !reasoning.at("default").is_string())
                {
                    return false;
                }
                const auto is_reasoning_option{ [](const nlohmann::json& value)
                {
                    return value == "off" || value == "on" || value == "low" || value == "medium" || value == "high";
                } };
                const nlohmann::json& options{ reasoning.at("allowed_options") };
                const nlohmann::json& default_value{ reasoning.at("default") };
                return std::all_of(options.begin(), options.end(), is_reasoning_option)
                    && is_reasoning_option(default_value)
                    && std::find(options.begin(), options.end(), default_value) != options.end();
            }

            bool IsLmStudioLoadedInstances(const nlohmann::json& instances)
            {
                if (!instances.is_array()) return false;
                return std::all_of(instances.begin(), instances.end(), [](const nlohmann::json& instance)
                {
                    if (!instance.is_object() || !instance.contains("id") || !instance.at("id").is_string()
                        || !instance.contains("config") || !instance.at("config").is_object())
                    {
                        return false;
                    }
                    const nlohmann::json& config{ instance.at("config") };
                    return IsNumberField(config, "context_length")
                        && (!config.contains("eval_batch_size") || IsNumberField(config, "eval_batch_size"))
                        && (!config.contains("parallel") || IsNumberField(config, "parallel"))
                        && (!config.contains("flash_attention") || config.at("flash_attention").is_boolean()
                            || config.at("flash_attention") == "auto")
                        && (!config.contains("num_experts") || IsNumberField(config, "num_experts"))
                        && (!config.contains("offload_kv_cache_to_gpu") || config.at("offload_kv_cache_to_gpu").is_boolean());
                });
            }

            bool IsLmStudioModelManagementResponse(const nlohmann::json& response_json, std::string_view action,
                std::string_view expected_instance_id, std::string_view expected_job_id)
            {
                if (!response_json.is_object()) return false;
                const auto is_non_empty_string{ [](const nlohmann::json& object, const char* key)
                {
                    return object.contains(key) && object.at(key).is_string()
                        && !object.at(key).get_ref<const std::string&>().empty();
                } };
                const auto is_optional_number{ [&response_json](const char* key)
                {
                    return !response_json.contains(key) || (response_json.at(key).is_number()
                        && response_json.at(key).get<double>() >= 0.0);
                } };
                const auto is_optional_string{ [&response_json](const char* key)
                {
                    return !response_json.contains(key) || response_json.at(key).is_string();
                } };
                if (action == "load")
                {
                    if (!response_json.contains("type") || !response_json.at("type").is_string())
                    {
                        return false;
                    }
                    if (!(response_json.at("type") == "llm" || response_json.at("type") == "embedding"
                        || response_json.at("type") == "decision")) return false;
                    if (response_json.contains("load_config"))
                    {
                        const nlohmann::json& config{ response_json.at("load_config") };
                        if (!config.is_object() || !config.contains("context_length")
                            || !config.at("context_length").is_number() || config.at("context_length").get<double>() < 0.0
                            || (config.contains("eval_batch_size") && !config.at("eval_batch_size").is_number())
                            || (config.contains("num_experts") && !config.at("num_experts").is_number())
                            || (config.contains("flash_attention") && !config.at("flash_attention").is_boolean())
                            || (config.contains("offload_kv_cache_to_gpu") && !config.at("offload_kv_cache_to_gpu").is_boolean()))
                        {
                            return false;
                        }
                    }
                    return is_non_empty_string(response_json, "instance_id")
                        && response_json.contains("load_time_seconds") && response_json.at("load_time_seconds").is_number()
                        && response_json.at("load_time_seconds").get<double>() >= 0.0
                        && response_json.contains("status") && response_json.at("status") == "loaded";
                }
                if (action == "unload")
                {
                    return is_non_empty_string(response_json, "instance_id")
                        && response_json.at("instance_id").get_ref<const std::string&>() == expected_instance_id;
                }
                const auto is_download_status{ [](const nlohmann::json& status, bool allow_already_downloaded)
                {
                    return status.is_string() && (status == "downloading" || status == "paused" || status == "completed"
                        || status == "failed" || (allow_already_downloaded && status == "already_downloaded"));
                } };
                if (action == "download")
                {
                    if (!response_json.contains("status") || !is_download_status(response_json.at("status"), true)
                        || !is_optional_number("total_size_bytes") || !is_optional_string("started_at")
                        || !is_optional_string("completed_at")
                        || (response_json.contains("job_id") && !is_non_empty_string(response_json, "job_id")))
                    {
                        return false;
                    }
                    const bool already_downloaded{ response_json.at("status") == "already_downloaded" };
                    return (!already_downloaded || !response_json.contains("job_id"))
                        && (!already_downloaded || (!response_json.contains("total_size_bytes")
                            && !response_json.contains("started_at")))
                        && (response_json.at("status") != "completed" || is_non_empty_string(response_json, "completed_at"));
                }
                if (action == "download-status")
                {
                    return is_non_empty_string(response_json, "job_id")
                        && response_json.at("job_id").get_ref<const std::string&>() == expected_job_id
                        && response_json.contains("status") && is_download_status(response_json.at("status"), false)
                        && is_optional_number("bytes_per_second") && is_optional_number("total_size_bytes")
                        && is_optional_number("downloaded_bytes") && is_optional_string("estimated_completion")
                        && is_optional_string("completed_at") && is_optional_string("started_at")
                        && (response_json.at("status") != "completed" || is_non_empty_string(response_json, "completed_at"));
                }
                return false;
            }

            bool IsLmStudioNativeModel(const nlohmann::json& model)
            {
                if (!model.is_object() || !model.contains("type") || !model.at("type").is_string()
                    || (model.at("type") != "llm" && model.at("type") != "embedding" && model.at("type") != "decision")
                    || !model.contains("publisher") || !model.at("publisher").is_string()
                    || !model.contains("key") || !model.at("key").is_string()
                    || !model.contains("display_name") || !model.at("display_name").is_string()
                    || !model.contains("quantization") || !model.contains("size_bytes") || !model.at("size_bytes").is_number()
                    || !IsOptionalNullableString(model, "params_string")
                    || !model.contains("loaded_instances") || !IsLmStudioLoadedInstances(model.at("loaded_instances"))
                    || !model.contains("max_context_length")
                    || (!model.at("max_context_length").is_null() && !model.at("max_context_length").is_number())
                    || !model.contains("format")
                    || (!model.at("format").is_null() && (!model.at("format").is_string()
                        || (model.at("format") != "gguf" && model.at("format") != "mlx")))
                    || !IsOptionalNullableString(model, "architecture") || !IsOptionalNullableString(model, "description")
                    || (model.contains("variants") && !IsStringArray(model.at("variants")))
                    || (model.contains("variants") && (!model.contains("selected_variant")
                        || !model.at("selected_variant").is_string()))
                    || (!model.contains("variants") && model.contains("selected_variant"))
                    || (model.contains("decision_type") && !model.at("decision_type").is_string())
                    || (model.contains("has_vision_adapter") && !model.at("has_vision_adapter").is_boolean()))
                {
                    return false;
                }
                const nlohmann::json& quantization{ model.at("quantization") };
                if (!quantization.is_null() && (!quantization.is_object() || !quantization.contains("name")
                    || (!quantization.at("name").is_null() && !quantization.at("name").is_string())
                    || !IsNumberField(quantization, "bits_per_weight")))
                {
                    return false;
                }
                if (!model.contains("capabilities")) return true;
                const nlohmann::json& capabilities{ model.at("capabilities") };
                if (!capabilities.is_object() || !capabilities.contains("vision") || !capabilities.at("vision").is_boolean()
                    || !capabilities.contains("trained_for_tool_use") || !capabilities.at("trained_for_tool_use").is_boolean())
                {
                    return false;
                }
                return !capabilities.contains("reasoning") || IsLmStudioReasoning(capabilities.at("reasoning"));
            }

            bool IsLmStudioNativeModelList(const nlohmann::json& response_json)
            {
                return response_json.is_object() && response_json.contains("models") && response_json.at("models").is_array()
                    && std::all_of(response_json.at("models").begin(), response_json.at("models").end(), IsLmStudioNativeModel);
            }

            bool IsOllamaShowMetadata(const nlohmann::json& metadata)
            {
                const auto optional_string = [&metadata](const char* name)
                {
                    return !metadata.contains(name) || metadata.at(name).is_string();
                };
                const auto optional_object = [&metadata](const char* name)
                {
                    return !metadata.contains(name) || metadata.at(name).is_object();
                };
                const auto optional_string_array = [&metadata](const char* name)
                {
                    return !metadata.contains(name) || (metadata.at(name).is_array()
                        && std::all_of(metadata.at(name).begin(), metadata.at(name).end(),
                            [](const nlohmann::json& value) { return value.is_string(); }));
                };
                const auto optional_messages = [&metadata]()
                {
                    if (!metadata.contains("messages")) return true;
                    const nlohmann::json& messages{ metadata.at("messages") };
                    return messages.is_array() && std::all_of(messages.begin(), messages.end(), [](const nlohmann::json& message)
                    {
                        return message.is_object() && message.contains("role") && message.at("role").is_string()
                            && message.contains("content") && message.at("content").is_string()
                            && (!message.contains("thinking") || message.at("thinking").is_string())
                            && (!message.contains("tool_name") || message.at("tool_name").is_string())
                            && (!message.contains("tool_call_id") || message.at("tool_call_id").is_string())
                            && (!message.contains("images") || (message.at("images").is_array()
                                && std::all_of(message.at("images").begin(), message.at("images").end(),
                                    [](const nlohmann::json& image) { return image.is_object(); })))
                            && (!message.contains("tool_calls") || (message.at("tool_calls").is_array()
                                && std::all_of(message.at("tool_calls").begin(), message.at("tool_calls").end(),
                                    [](const nlohmann::json& tool_call) { return tool_call.is_object(); })));
                    });
                };
                const auto optional_tensors = [&metadata]()
                {
                    if (!metadata.contains("tensors")) return true;
                    const nlohmann::json& tensors{ metadata.at("tensors") };
                    return tensors.is_array() && std::all_of(tensors.begin(), tensors.end(), [](const nlohmann::json& tensor)
                    {
                        return tensor.is_object() && tensor.contains("name") && tensor.at("name").is_string()
                            && tensor.contains("type") && tensor.at("type").is_string()
                            && tensor.contains("shape") && tensor.at("shape").is_array()
                            && std::all_of(tensor.at("shape").begin(), tensor.at("shape").end(), IsNonNegativeInteger);
                    });
                };
                const auto optional_manifests = [&metadata]()
                {
                    if (!metadata.contains("manifests")) return true;
                    const nlohmann::json& manifests{ metadata.at("manifests") };
                    return manifests.is_array() && std::all_of(manifests.begin(), manifests.end(), [](const nlohmann::json& manifest)
                    {
                        return manifest.is_object()
                            && (!manifest.contains("digest") || manifest.at("digest").is_string())
                            && (!manifest.contains("runner") || manifest.at("runner").is_string())
                            && (!manifest.contains("format") || manifest.at("format").is_string())
                            && (!manifest.contains("selected") || manifest.at("selected").is_boolean());
                    });
                };
                return metadata.is_object()
                    && (!metadata.contains("runner") || metadata.at("runner").is_string())
                    && optional_string("license") && optional_string_array("licenses")
                    && optional_string("parameters") && optional_string("template") && optional_string("system")
                    && optional_string("renderer") && optional_string("parser") && optional_string("template_source")
                    && optional_string("remote_model") && optional_string("remote_host") && optional_string("modified_at")
                    && optional_string("requires") && optional_object("details") && optional_object("model_info")
                    && optional_object("projector_info") && optional_string_array("capabilities")
                    && optional_string_array("voices")
                    && (!metadata.contains("thinking") || IsOllamaThinkingDescriptor(metadata.at("thinking")))
                    && optional_messages() && optional_tensors() && optional_manifests()
                    && (!metadata.contains("serving_context_length") || IsNonNegativeInteger(metadata.at("serving_context_length")));
            }

            bool IsOllamaShowResponse(const nlohmann::json& response_json)
            {
                if (!IsOllamaShowMetadata(response_json)) return false;
                if (!response_json.contains("manifests")) return true;
                const nlohmann::json& manifests{ response_json.at("manifests") };
                return manifests.is_array() && std::all_of(manifests.begin(), manifests.end(), IsOllamaShowMetadata);
            }






        }

        std::string ListModels(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            const std::string& auth_key{ cfg.llm.backend_name == "text-generation-webui" && !cfg.tg.admin_api_key.empty()
                ? cfg.tg.admin_api_key : cfg.backend_connection.api_key };
            if (!auth_key.empty() && !(cfg.llm.backend_name == "koboldcpp"
                && (cfg.llm.models_target == "/api/tags" || cfg.llm.models_target.starts_with("/api/tags?"))))
                options.authorization = "Bearer " + auth_key;

            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, cfg.llm.models_target, {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (cfg.llm.backend_name == "text-generation-webui" && cfg.llm.models_target == "/v1/internal/model/list")
            {
                const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
                const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                if (!IsOllamaModelList(response_json, false))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama /api/tags response must contain model records with name, model, digest, size, and details" });
                }
            }
            else if (cfg.llm.backend_name == "koboldcpp" && cfg.llm.models_target == "/api/tags")
            {
                const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                if (!response_json.is_object() || !response_json.contains("models") || !response_json.at("models").is_array()
                    || !std::all_of(response_json.at("models").begin(), response_json.at("models").end(), [](const nlohmann::json& model)
                        { return model.is_object(); }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp Ollama /api/tags response must contain a models array of objects" });
                }
            }
            else if (cfg.llm.backend_name == "lm-studio" && cfg.llm.models_target == "/api/v1/models")
            {
                const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                if (!IsLmStudioNativeModelList(response_json))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio native model list response must contain documented model records" });
                }
            }
            else if (cfg.llm.backend_name == "lm-studio" && cfg.llm.models_target == "/api/v0/models")
            {
                const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
                const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
                const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
            else if (cfg.llm.backend_name == "vllm"
                && cfg.llm.models_target.starts_with("/v1/models")
                && (cfg.llm.models_target.size() == 10 || cfg.llm.models_target[10] == '?'))
            {
                const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                if (!response_json.is_object() || !response_json.contains("object") || response_json.at("object") != "list"
                    || !response_json.contains("data") || !response_json.at("data").is_array()
                    || !std::all_of(response_json.at("data").begin(), response_json.at("data").end(), [](const nlohmann::json& model)
                    {
                        return model.is_object() && model.contains("id") && model.at("id").is_string();
                    }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM OpenAI-compatible model list response must contain a list with string model IDs" });
                }
            }
            return response.body;
        }

        std::string ListRunningModels(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()
                && !(cfg.llm.backend_name == "koboldcpp" && cfg.ollama.running_models_target == "/api/ps"))
                options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, cfg.ollama.running_models_target, {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (cfg.llm.backend_name == "koboldcpp" && cfg.ollama.running_models_target == "/api/ps")
            {
                const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                if (!response_json.is_object() || !response_json.contains("models") || !response_json.at("models").is_array()
                    || !std::all_of(response_json.at("models").begin(), response_json.at("models").end(), [](const nlohmann::json& model)
                        { return model.is_object(); }))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp Ollama /api/ps response must contain a models array of objects" });
                }
            }
            if (cfg.llm.backend_name == "ollama")
            {
                const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                if (!IsOllamaModelList(response_json, true))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama /api/ps response must contain running model records with name, model, digest, size, and details" });
                }
            }
            return response.body;
        }

        std::string ShowModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            if (cfg.llm.model.empty())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "models show requires --model" });
            }
            if (cfg.llm.backend_name == "lm-studio")
            {
                if (!cfg.ollama.model_info_options.empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio models show does not accept --ollama-model-info-json" });
                }
                if (!hermit::internal::IsSafeIdentifierSegment(cfg.llm.model))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio model ID must not contain dot path components, backslashes, or control characters" });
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
                internal::AddApiHeaders(cfg, request);
                const public_api::HttpResponseData response{ executor(request) };
                public_api::EnsureSuccess(response);
                const nlohmann::json model = llm::internal::ParseResponseJson(response.body);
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
                nlohmann::json extra_options;
                try { extra_options = hermit::internal::ParseJsonWithUniqueKeys(cfg.ollama.model_info_options); }
                catch (const std::invalid_argument&)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "--ollama-model-info-json requires unique JSON keys and at most 128 nesting levels" });
                }
                if (!extra_options.is_object() || extra_options.contains("model"))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "--ollama-model-info-json must be a JSON object without the reserved model field" });
                }
                body.update(extra_options);
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()
                && !(cfg.llm.backend_name == "koboldcpp" && cfg.ollama.model_info_target == "/api/show"))
                options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.backend_connection.host, cfg.backend_connection.port, cfg.ollama.model_info_target, body.dump(), std::move(options)) };
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (cfg.llm.backend_name == "koboldcpp" && cfg.ollama.model_info_target == "/api/show")
            {
                const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                if (!response_json.is_object())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "KoboldCpp Ollama /api/show response must be an object" });
                }
            }
            else if (cfg.llm.backend_name == "ollama")
            {
                const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
                if (!IsOllamaShowResponse(response_json))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Ollama /api/show response must be an object with correctly typed model metadata" });
                }
            }
            return response.body;
        }

        public_api::HttpRequestData internal::BuildLmStudioModelActionRequest(const Config& cfg)
        {
            const auto* contract{ internal::FindModelActionContract("lm-studio", cfg.llm.model_action) };
            if (!contract)
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "unsupported LM Studio model action" });
            nlohmann::json body = internal::ParseModelActionJson(cfg.llm.model_action_options);
            if (!body.is_object())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "--model-action-json must be a JSON object" });
            }

            public_api::HttpRequestData request;
            if (cfg.llm.model_action == "load" || cfg.llm.model_action == "download")
            {
                if (!body.contains("model") || !body.at("model").is_string() || body.at("model").get_ref<const std::string&>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio model load/download options require a non-empty model field" });
                }
                request = public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
                    std::string{ contract->target }, body.dump());
            }
            else if (cfg.llm.model_action == "unload")
            {
                if (!body.contains("instance_id") || !body.at("instance_id").is_string()
                    || body.at("instance_id").get_ref<const std::string&>().empty())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio model unload options require a non-empty instance_id field" });
                }
                request = public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
                    std::string{ contract->target }, body.dump());
            }
            else if (cfg.llm.model_action == "download-status")
            {
                if (!body.contains("job_id") || !body.at("job_id").is_string()
                    || body.at("job_id").get_ref<const std::string&>().empty() || body.size() != 1)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio download-status options require only a non-empty job_id field" });
                }
                const std::string& job_id{ body.at("job_id").get_ref<const std::string&>() };
                if (!hermit::internal::IsSafeIdentifierSegment(job_id))
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "LM Studio download-status job_id must not contain dot path components, backslashes, or control characters" });
                }
                boost::urls::url url{ contract->target };
                url.segments().push_back("status");
                url.segments().push_back(job_id);
                request = public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port, url.encoded_path(), {});
                request.method = public_api::HttpMethod::kGet;
            }
            else
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "unsupported LM Studio model action" });
            }

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            request.options = std::move(options);
            internal::AddApiHeaders(cfg, request);
            return request;
        }

        std::string ManageLmstudioModel(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const auto request{ internal::BuildLmStudioModelActionRequest(cfg) };
            const nlohmann::json body = internal::ParseModelActionJson(cfg.llm.model_action_options);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            const std::string_view expected_instance_id{ cfg.llm.model_action == "unload"
                ? std::string_view{ body.at("instance_id").get_ref<const std::string&>() } : std::string_view{} };
            const std::string_view expected_job_id{ cfg.llm.model_action == "download-status"
                ? std::string_view{ body.at("job_id").get_ref<const std::string&>() } : std::string_view{} };
            if (!IsLmStudioModelManagementResponse(response_json, cfg.llm.model_action, expected_instance_id, expected_job_id))
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "LM Studio model management response does not match the documented schema" });
            }
            return response.body;
        }

    } // namespace llm
} // namespace hermit
