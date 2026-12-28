#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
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
        std::string CallLlamaCppTool(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json input = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!input.is_object() || input.size() != 2 || !input.contains("tool") || !input.at("tool").is_string()
                || input.at("tool").get_ref<const std::string&>().empty() || !input.contains("params") || !input.at("params").is_object())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp tool call requires a tool name and params object" });
            for (const char* field : { "cwd", "runtime", "conversation_id", "resp_type" })
                if (input.at("params").contains(field))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "llama.cpp tool routing fields must be supplied as HTTP headers" });
            if (std::any_of(cfg.llama_cpp.conversation_id.begin(), cfg.llama_cpp.conversation_id.end(),
                [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "Invalid conversation ID" });
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            auto request{ public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
                "/tools", input.dump(), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            if (!cfg.llama_cpp.conversation_id.empty()) request.headers.emplace("X-Conversation-Id", cfg.llama_cpp.conversation_id);
            const auto response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (!internal::ParseResponseJson(response.body).is_object())
                hermit::ThrowBackendResponse("Invalid llama.cpp tool response");
            return response.body;
        }

        std::string ListLlamaCppTools(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            auto request{ public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
                "/tools", {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            const auto response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json tools = internal::ParseResponseJson(response.body);
            if (!tools.is_array() || !std::all_of(tools.begin(), tools.end(), [](const nlohmann::json& tool)
                {
                      return tool.is_object() && tool.contains("tool") && tool.at("tool").is_string()
                          && !tool.at("tool").get_ref<const std::string&>().empty()
                        && tool.contains("display_name") && tool.at("display_name").is_string()
                        && tool.contains("type") && tool.at("type").is_string()
                        && tool.contains("permissions") && tool.at("permissions").is_object()
                          && tool.at("permissions").contains("write") && tool.at("permissions").at("write").is_boolean()
                          && (!tool.contains("uses_cwd") || tool.at("uses_cwd").is_boolean())
                          && (!tool.contains("mcp_server") || tool.at("mcp_server").is_string())
                          && (tool.at("type") != "mcp" || (tool.contains("mcp_server")
                              && tool.at("mcp_server").is_string() && !tool.at("mcp_server").get_ref<const std::string&>().empty()))
                          && tool.contains("definition") && tool.at("definition").is_object();
                }))
                hermit::ThrowBackendResponse("Invalid llama.cpp tool catalog");
            std::unordered_set<std::string> names;
            for (const auto& tool : tools)
                if (!names.insert(tool.at("tool").get<std::string>()).second)
                    hermit::ThrowBackendResponse("Duplicate llama.cpp tool name");
            return response.body;
        }

        std::string CreateLlamaCppTask(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json input = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!input.is_object() || input.size() != 2 || !input.contains("conv_id") || !input.at("conv_id").is_string()
                || input.at("conv_id").get_ref<const std::string&>().empty() || !input.contains("from_exec_id")
                || !input.at("from_exec_id").is_number_integer() || input.at("from_exec_id").get<std::int64_t>() <= 0
                || input.at("from_exec_id").get<std::int64_t>() > std::numeric_limits<int>::max())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp task create requires a conversation ID and positive from_exec_id" });
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            auto request{ public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
                "/tools/tasks", input.dump(), std::move(options)) };
            request.method = public_api::HttpMethod::kPost;
            request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const auto response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json result = internal::ParseResponseJson(response.body);
            const auto& conversation{ input.at("conv_id").get_ref<const std::string&>() };
            if (!result.is_object() || !result.contains("id") || !result.at("id").is_number_integer()
                || result.at("id") != input.at("from_exec_id") || !result.contains("conv_id")
                || result.at("conv_id") != conversation.substr(0, conversation.find("::"))
                || !result.contains("status") || !result.at("status").is_string()
                || !result.contains("offset") || !result.at("offset").is_number_integer()
                || result.at("offset").get<std::int64_t>() < 0)
                hermit::ThrowBackendResponse("Invalid llama.cpp task create response");
            return response.body;
        }

        std::string StopLlamaCppTask(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json input = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!input.is_object() || input.size() != 2 || !input.contains("conv_id") || !input.at("conv_id").is_string()
                || input.at("conv_id").get_ref<const std::string&>().empty() || !input.contains("id")
                || !input.at("id").is_number_integer() || input.at("id").get<std::int64_t>() <= 0
                || input.at("id").get<std::int64_t>() > std::numeric_limits<int>::max())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp task stop requires a conversation ID and positive task ID" });
            boost::urls::url target{ "/tools/tasks" };
            target.params().set("conv_id", input.at("conv_id").get<std::string>());
            target.params().set("id", input.at("id").dump());
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            auto request{ public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
                target.encoded_target(), {}, std::move(options)) };
            request.method = public_api::HttpMethod::kDelete;
            internal::AddApiHeaders(cfg, request);
            const auto response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json result = internal::ParseResponseJson(response.body);
            const auto& conversation{ input.at("conv_id").get_ref<const std::string&>() };
            if (!result.is_object() || !result.contains("id") || result.at("id") != input.at("id")
                || !result.contains("conv_id") || result.at("conv_id") != conversation.substr(0, conversation.find("::"))
                || !result.contains("status") || !result.at("status").is_string()
                || (result.at("status") != "stopped" && result.at("status") != "exited"))
                hermit::ThrowBackendResponse("Invalid llama.cpp task stop response");
            return response.body;
        }

        std::string GetLlamaCppTaskOutput(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const nlohmann::json input = internal::ParseGenerationJson(cfg.llm.api_options);
            if (!input.is_object() || (input.is_object() && input.size() > (input.contains("from") ? 3U : 2U))
                || !input.contains("conv_id") || !input.at("conv_id").is_string()
                || input.at("conv_id").get_ref<const std::string&>().empty() || !input.contains("id")
                || !input.at("id").is_number_integer() || input.at("id").get<std::int64_t>() <= 0
                || input.at("id").get<std::int64_t>() > std::numeric_limits<int>::max()
                || (input.contains("from") && (!input.at("from").is_number_integer() || input.at("from").get<std::int64_t>() < 0)))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "llama.cpp task output requires a conversation ID, positive task ID and non-negative offset" });
            boost::urls::url target{ "/tools/tasks/output" };
            target.params().set("conv_id", input.at("conv_id").get<std::string>());
            target.params().set("id", input.at("id").dump());
            if (input.contains("from")) target.params().set("from", input.at("from").dump());
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            auto request{ public_api::MakeHttpRequestData(cfg.backend_connection.host, cfg.backend_connection.port,
                target.encoded_target(), {}, std::move(options)) };
            request.method = public_api::HttpMethod::kGet;
            internal::AddApiHeaders(cfg, request);
            const auto response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json result = internal::ParseResponseJson(response.body);
            if (!result.is_object() || !result.contains("id") || result.at("id") != input.at("id")
                || !result.contains("conv_id") || !result.at("conv_id").is_string()
                || result.at("conv_id") != input.at("conv_id").get<std::string>().substr(0, input.at("conv_id").get<std::string>().find("::"))
                || !result.contains("output") || !result.at("output").is_string()
                || !result.contains("next") || !result.at("next").is_number_integer() || result.at("next").get<std::int64_t>() < 0
                || !result.contains("skipped") || !result.at("skipped").is_number_integer() || result.at("skipped").get<std::int64_t>() < 0
                || !result.contains("status") || !result.at("status").is_string())
                hermit::ThrowBackendResponse("Invalid llama.cpp task output response");
            return response.body;
        }

        std::string LlamaCppStorageSettings(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            const bool write{ cfg.llm.model_action == "set" };
            if (!write && cfg.llm.model_action != "get") throw std::invalid_argument{ "action" };
            if (!write && !cfg.llm.api_options.empty()) throw std::invalid_argument{ "unexpected settings body" };
            nlohmann::json body;
            if (write)
            {
                body = nlohmann::json::parse(cfg.llm.api_options, nullptr, false);
                if (!body.is_object()) throw std::invalid_argument{ "settings object required" };
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            if (!cfg.backend_connection.api_key.empty()) options.authorization = "Bearer " + cfg.backend_connection.api_key;
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.backend_connection.host,
                cfg.backend_connection.port, "/storage/settings", write ? body.dump() : std::string{}, std::move(options)) };
            request.method = write ? public_api::HttpMethod::kPost : public_api::HttpMethod::kGet;
            if (write) request.content_type = "application/json";
            internal::AddApiHeaders(cfg, request);
            const auto response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json result = internal::ParseResponseJson(response.body);
            if (!result.is_object() || !result.contains("writable") || !result.at("writable").is_boolean()
                || (result.at("writable").get<bool>() && (!result.contains("path") || !result.at("path").is_string()
                    || !result.contains("settings") || (!result.at("settings").is_null() && !result.at("settings").is_object()))))
                hermit::ThrowBackendResponse("Invalid llama.cpp storage settings response");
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
                hermit::ThrowBackendResponse("llama.cpp slots response must be an array of records with non-negative id and boolean is_processing");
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
                hermit::ThrowBackendResponse("llama.cpp slot-cache response must contain the requested id_slot and non-negative action counters; save/restore also require the requested filename");
            }
            if ((is_save || is_restore) && response_json.contains("timings")
                && (!response_json.at("timings").is_object() || !response_json.at("timings").contains(is_save ? "save_ms" : "restore_ms")
                    || !response_json.at("timings").at(is_save ? "save_ms" : "restore_ms").is_number()))
            {
                hermit::ThrowBackendResponse("llama.cpp slot-cache timings must contain numeric save_ms or restore_ms when present");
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
                hermit::ThrowBackendResponse("llama.cpp metrics response must contain Prometheus llamacpp metric records");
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
                hermit::ThrowBackendResponse("llama.cpp properties response must contain generation settings, total_slots, modalities, and is_sleeping");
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
                hermit::ThrowBackendResponse("llama.cpp apply-template response must contain a string prompt");
            }
            return response.body;
        }
    } // namespace llm
} // namespace hermit
