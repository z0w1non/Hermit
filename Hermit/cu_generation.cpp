#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "errors.hpp"
#include "config.hpp"
#include "cu_generation_api.hpp"
#include "cu_websocket_api.hpp"
#include "json_object_keys_internal.hpp"
#include "log.hpp"
#include "path_segment_internal.hpp"
#include "public_http_adapter.hpp"
#include "tcp.hpp"

namespace hermit
{
    namespace cu
    {
        void SendRequest(const Config& cfg, std::string_view prompt)
        {
            Tcp transport;
            SendRequest(cfg, prompt, public_api::MakeTimedHttpExecutor(
                [&transport](std::string_view host, std::string_view port, const Tcp::Request& request,
                    const public_api::HttpTransportOptions& options)
                {
                    transport.expires_after(options.connect_timeout).Connect(host, port);
                    return transport.expires_after(options.request_timeout).PerformRequest(request, false);
                }));
        }

        static void SendRequestImpl(const Config& cfg, std::string_view prompt, const public_api::HttpExecutor& executor,
            const public_api::BinaryStorage* storage)
        {
            const std::string_view host{ cfg.cu.host };
            const std::string_view port{ cfg.cu.port };
            const std::string_view target{ cfg.cu.prompt_target };

            nlohmann::json json;
            nlohmann::json prompt_json = nlohmann::json::parse(prompt);
            json["prompt"] = prompt_json;

            const std::string request_body{ json.dump() };
            HERMIT_LOG(debug) << "Sending HTTP request body (" << request_body.size() << " bytes)";

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(host, port, target, request_body, options) };
            request.method = public_api::HttpMethod::kPost;
            AddComfyApiHeaders(cfg, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            HERMIT_LOG(debug) << "Received HTTP response body (" << response.body.size() << " bytes)";

            const nlohmann::json response_json = hermit::internal::ParseJsonWithUniqueKeys(response.body);
            const std::string prompt_id{ response_json.at("prompt_id").get<std::string>() };
            HERMIT_LOG(info) << "Queued successfully";

            const std::vector<GeneratedFileInfo> target_files{ ReceiveGeneratedFileInfo(cfg, prompt_id, executor) };
            HERMIT_LOG(info) << "Generation complete";

            if (storage)
            {
                WriteGeneratedFiles(cfg, target_files, executor, *storage);
            }
            else
            {
                WriteGeneratedFiles(cfg, target_files, executor);
            }
        }

        void SendRequest(const Config& cfg, std::string_view prompt, const Tcp::RequestExecutor& executor)
        {
            SendRequestImpl(cfg, prompt, public_api::MakeHttpExecutor(executor), nullptr);
        }

        void SendRequest(const Config& cfg, std::string_view prompt, const Tcp::RequestExecutor& executor,
            const public_api::BinaryStorage& storage)
        {
            SendRequestImpl(cfg, prompt, public_api::MakeHttpExecutor(executor), &storage);
        }

        void SendRequest(const Config& cfg, std::string_view prompt, const public_api::HttpExecutor& executor)
        {
            SendRequestImpl(cfg, prompt, executor, nullptr);
        }

        void SendRequest(const Config& cfg, std::string_view prompt, const public_api::HttpExecutor& executor,
            const public_api::BinaryStorage& storage)
        {
            SendRequestImpl(cfg, prompt, executor, &storage);
        }

        void SendRequest(const Config& cfg, std::string_view prompt, const public_api::BinaryStorage& storage)
        {
            Tcp transport;
            SendRequest(cfg, prompt, public_api::MakeTimedHttpExecutor(
                [&transport](std::string_view host, std::string_view port, const Tcp::Request& request,
                    const public_api::HttpTransportOptions& options)
                {
                    transport.expires_after(options.connect_timeout).Connect(host, port);
                    return transport.expires_after(options.request_timeout).PerformRequest(request, false);
                }), storage);
        }

        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config& cfg, std::string_view prompt_id)
        {
            Tcp transport;
            const auto executor{ public_api::MakeTimedHttpExecutor(
                [&transport](std::string_view host, std::string_view port, const Tcp::Request& request,
                    const public_api::HttpTransportOptions& options)
                {
                    transport.expires_after(options.connect_timeout).Connect(host, port);
                    return transport.expires_after(options.request_timeout).PerformRequest(request, false);
                }) };
            return ReceiveGeneratedFileInfo(cfg, prompt_id, executor,
                [](std::chrono::milliseconds duration) { std::this_thread::sleep_for(duration); });
        }

        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config& cfg, std::string_view prompt_id, const Tcp::RequestExecutor& executor)
        {
            return ReceiveGeneratedFileInfo(cfg, prompt_id, executor,
                [](std::chrono::milliseconds duration) { std::this_thread::sleep_for(duration); });
        }

        static std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfoImpl(const Config& cfg, std::string_view prompt_id,
            const public_api::HttpExecutor& executor, const WaitFunction& wait, const HistoryClock& clock)
        {
            std::vector<GeneratedFileInfo> target_files;

            if (!hermit::internal::IsSafeIdentifierSegment(prompt_id))
                throw std::invalid_argument{ "ComfyUI history requires a safe prompt ID" };

            boost::urls::url url{};
            url.set_path("/history");
            url.segments().push_back(prompt_id);

            const auto deadline{ clock() + std::chrono::seconds{ cfg.timeout_request ? cfg.timeout_request : 300U } };
            while (true)
            {
                const auto remaining{ deadline - clock() };
                if (remaining <= std::chrono::steady_clock::duration::zero()) break;
                wait((std::min)(std::chrono::milliseconds{ 1000 }, std::chrono::ceil<std::chrono::milliseconds>(remaining)));
                const auto request_remaining{ deadline - clock() };
                if (request_remaining <= std::chrono::steady_clock::duration::zero()) break;

                public_api::HttpRequestData request{ public_api::MakeHttpRequestData(cfg.cu.host, cfg.cu.port,
                    url.encoded_path(), {}) };
                request.method = public_api::HttpMethod::kGet;
                request.options.request_timeout = std::chrono::ceil<std::chrono::milliseconds>(request_remaining);
                request.options.connect_timeout = cfg.timeout_connect ? (std::min)(std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::seconds{ cfg.timeout_connect }), request.options.request_timeout) : request.options.request_timeout;
                const public_api::HttpResponseData history_response{ executor(request) };
                if (clock() >= deadline) break;
                public_api::EnsureSuccess(history_response);

                const nlohmann::json history_json = hermit::internal::ParseJsonWithUniqueKeys(history_response.body);

                if (!history_json.is_object())
                {
                    throw std::runtime_error{ "ComfyUI history response must be an object" };
                }

                try
                {
                    const nlohmann::json& prompt_response_obj{ history_json.at(prompt_id) };

                    if (prompt_response_obj.contains("status") && !prompt_response_obj.at("status").is_null())
                    {
                        const nlohmann::json& status_object{ prompt_response_obj.at("status") };
                        if (!status_object.is_object()
                            || (status_object.contains("status_str") && (!status_object.at("status_str").is_string()
                                || (status_object.at("status_str") != "success" && status_object.at("status_str") != "error")))
                            || (status_object.contains("completed") && !status_object.at("completed").is_boolean()))
                            throw std::runtime_error{ "Invalid ComfyUI history status" };
                        if (status_object.contains("status_str") && status_object.at("status_str") == "error")
                        {
                            hermit::ThrowException(ComfyUiGenerationException{} << error_info::Description{ "ComfyUI generation failed on server" });
                        }
                        if (status_object.contains("completed") && status_object.at("completed").is_boolean()
                            && !status_object.at("completed").get<bool>()) continue;
                        if (status_object.contains("completed") && status_object.at("completed").is_boolean()
                            && status_object.at("completed").get<bool>())
                        {
                            const bool has_outputs{ prompt_response_obj.contains("outputs")
                                && prompt_response_obj.at("outputs").is_object() };
                            if (!has_outputs)
                                throw std::runtime_error{ "Completed ComfyUI history has no output object" };
                        }
                    }

                    target_files.clear();

                    const nlohmann::json& outputs_object{ prompt_response_obj.at("outputs") };
                    for (const auto& [key, value] : outputs_object.items())
                    {
                        if (!value.is_object())
                        {
                            continue;
                        }

                        for (const auto& [prop_key, file_list] : value.items())
                        {
                            if (!file_list.is_array())
                            {
                                continue;
                            }

                            for (const nlohmann::json& file_item : file_list)
                            {
                                if (!file_item.is_object()
                                    || !file_item.contains("filename")
                                    || !file_item.contains("type"))
                                {
                                    continue;
                                }

                                target_files.emplace_back
                                (
                                    file_item.at("filename").get<std::string>(),
                                    file_item.value("subfolder", ""),
                                    file_item.at("type").get<std::string>()
                                );
                            }
                        }
                    }

                    if (!target_files.empty())
                    {
                        return target_files;
                    }
                    if (prompt_response_obj.contains("status") && prompt_response_obj.at("status").is_object()
                        && prompt_response_obj.at("status").contains("completed")
                        && prompt_response_obj.at("status").at("completed").is_boolean()
                        && prompt_response_obj.at("status").at("completed").get<bool>())
                        throw std::runtime_error{ "Completed ComfyUI generation returned no files" };
                }
                catch (const nlohmann::json::out_of_range&)
                {
                    continue;
                }
            }

            throw std::runtime_error{ "ComfyUI history polling limit exceeded" };
        }

        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config& cfg, std::string_view prompt_id,
            const Tcp::RequestExecutor& executor, const WaitFunction& wait)
        {
            return ReceiveGeneratedFileInfo(cfg, prompt_id, public_api::MakeHttpExecutor(executor), wait);
        }

        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config& cfg, std::string_view prompt_id,
            const public_api::HttpExecutor& executor, const WaitFunction& wait)
        {
            return ReceiveGeneratedFileInfo(cfg, prompt_id, executor, wait, [] { return std::chrono::steady_clock::now(); });
        }

        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config& cfg, std::string_view prompt_id,
            const public_api::HttpExecutor& executor, const WaitFunction& wait, const HistoryClock& clock)
        {
            const public_api::HttpExecutor with_headers{ [&cfg, &executor](const public_api::HttpRequestData& original)
            {
                public_api::HttpRequestData request{ original };
                AddComfyApiHeaders(cfg, request);
                return executor(request);
            } };
            return ReceiveGeneratedFileInfoImpl(cfg, prompt_id, with_headers, wait, clock);
        }

        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config& cfg, std::string_view prompt_id, const public_api::HttpExecutor& executor)
        {
            return ReceiveGeneratedFileInfo(cfg, prompt_id, executor,
                [](std::chrono::milliseconds duration) { std::this_thread::sleep_for(duration); });
        }
    } // namespace cu
} // namespace hermit
