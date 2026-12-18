#include <algorithm>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/url.hpp>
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
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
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
            internal::AddApiHeaders(cfg, request);
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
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
            internal::AddApiHeaders(cfg, request);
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
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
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
            const nlohmann::json request_json = internal::ParseGenerationJson(cfg.llm.api_options);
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
            internal::AddApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = internal::ParseResponseJson(response.body);
            if (!response_json.is_object() || !response_json.contains("prompt") || !response_json.at("prompt").is_string())
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp apply-template response must contain a string prompt" });
            }
            return response.body;
        }
    } // namespace llm
} // namespace hermit
