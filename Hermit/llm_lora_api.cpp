#include <algorithm>
#include <chrono>
#include <cstdint>
#include <new>
#include <stdexcept>
#include <string_view>
#include <string>
#include <utility>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "model_action_json_internal.hpp"
#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "public_http_api.hpp"
#include "path_segment_internal.hpp"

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
            try
            {
                internal::AddApiHeaders(cfg, request);
            }
            catch (const std::bad_alloc&) { throw; }
            catch (const std::exception&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Invalid HTTP request headers" });
            }
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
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
            const nlohmann::json body = internal::ParseModelActionJson(cfg.llm.model_action_options);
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
                    if (!hermit::internal::IsSafeIdentifierSegment(body.at(name_key).get_ref<const std::string&>()))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "LoRA adapter name must not be a dot segment or contain control characters" });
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
            try
            {
                internal::AddApiHeaders(cfg, request);
            }
            catch (const std::bad_alloc&) { throw; }
            catch (const std::exception&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Invalid HTTP request headers" });
            }
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
if (cfg.llm.backend_name == "ollama" && cfg.ollama.running_models_target == "/api/ps")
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
            try
            {
                internal::AddApiHeaders(cfg, request);
            }
            catch (const std::bad_alloc&) { throw; }
            catch (const std::exception&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Invalid HTTP request headers" });
            }
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json adapters = llm::internal::ParseResponseJson(response.body);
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
            const nlohmann::json adapters = llm::internal::ParseGenerationJson(cfg.llm.api_options);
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
            try
            {
                internal::AddApiHeaders(cfg, request);
            }
            catch (const std::bad_alloc&) { throw; }
            catch (const std::exception&)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Invalid HTTP request headers" });
            }
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = llm::internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("success") || !response_json.at("success").is_boolean()
                || !response_json.at("success").get<bool>())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp LoRA update response must contain success=true" });
            }
            return response.body;
        }

    } // namespace llm
} // namespace hermit
