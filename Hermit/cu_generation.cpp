#include <chrono>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <boost/url.hpp>
#include "nlohmann/json.hpp"

#include "errors.hpp"
#include "generation.hpp"
#include "log.hpp"
#include "public_http_adapter.hpp"
#include "tcp.hpp"

namespace hermit
{
    namespace cu
    {
        void SendRequest(const Config& cfg, std::string_view prompt)
        {
            Tcp transport;
            SendRequest(cfg, prompt,
                [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request)
                {
                    transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                    return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).PerformRequest(request);
                });
        }

        static void send_request_impl(const Config& cfg, std::string_view prompt, const Tcp::RequestExecutor& executor,
            const public_api::BinaryStorage* storage)
        {
            const std::string_view host{ cfg.cu.host };
            const std::string_view port{ cfg.cu.port };
            const std::string_view target{ cfg.cu.prompt_target };

            nlohmann::json json;
            nlohmann::json prompt_json{ nlohmann::json::parse(prompt) };
            json["prompt"] = prompt_json;

            const std::string request_body{ json.dump() };
            HERMIT_LOG(info) << "Send JSON\n```\n" << request_body << "\n```";

            Tcp::Request request{ Tcp::MakePostJsonRequest(host, target, request_body) };
            request.prepare_payload();

            const Tcp::Response response{ executor(host, port, request) };
            Tcp::EnsureSuccess(response);
            HERMIT_LOG(info) << "Response: " << response.body();

            nlohmann::json response_json{ nlohmann::json::parse(response.body()) };
            const std::string prompt_id{ response_json.at("prompt_id").get<std::string>() };
            HERMIT_LOG(info) << "Queued successfully. Prompt ID: " << prompt_id;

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
            send_request_impl(cfg, prompt, executor, nullptr);
        }

        void SendRequest(const Config& cfg, std::string_view prompt, const Tcp::RequestExecutor& executor,
            const public_api::BinaryStorage& storage)
        {
            send_request_impl(cfg, prompt, executor, &storage);
        }

        void SendRequest(const Config& cfg, std::string_view prompt, const public_api::HttpExecutor& executor)
        {
            SendRequest(cfg, prompt, public_api::MakeTcpExecutor(executor));
        }

        void SendRequest(const Config& cfg, std::string_view prompt, const public_api::HttpExecutor& executor,
            const public_api::BinaryStorage& storage)
        {
            SendRequest(cfg, prompt, public_api::MakeTcpExecutor(executor), storage);
        }

        void SendRequest(const Config& cfg, std::string_view prompt, const public_api::BinaryStorage& storage)
        {
            Tcp transport;
            SendRequest(cfg, prompt,
                [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request)
                {
                    transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                    return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).PerformRequest(request);
                }, storage);
        }

        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config& cfg, std::string_view prompt_id)
        {
            Tcp transport;
            return ReceiveGeneratedFileInfo(cfg, prompt_id,
                [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request)
                {
                    transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                    return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).PerformRequest(request);
                },
                [](std::chrono::milliseconds duration) { std::this_thread::sleep_for(duration); });
        }

        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config& cfg, std::string_view prompt_id, const Tcp::RequestExecutor& executor)
        {
            return ReceiveGeneratedFileInfo(cfg, prompt_id, executor,
                [](std::chrono::milliseconds duration) { std::this_thread::sleep_for(duration); });
        }

        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config& cfg, std::string_view prompt_id, const Tcp::RequestExecutor& executor, const WaitFunction& wait)
        {
            std::vector<GeneratedFileInfo> target_files;

            boost::urls::url url{};
            url.set_path("/history");
            url.segments().push_back(prompt_id);

            while (true)
            {
                wait(std::chrono::milliseconds{ 1000 });

                const Tcp::Request request{ Tcp::MakeGetJsonRequest(cfg.cu.host, url.encoded_path()) };
                const Tcp::Response history_response{ executor(cfg.cu.host, cfg.cu.port, request) };
                Tcp::EnsureSuccess(history_response);

                nlohmann::json history_json{ nlohmann::json::parse(history_response.body()) };

                if (!history_json.is_object())
                {
                    continue;
                }

                try
                {
                    const nlohmann::json& prompt_response_obj{ history_json.at(prompt_id) };

                    try
                    {
                        const nlohmann::json& status_object{ prompt_response_obj.at("status") };
                        const std::string status_str{ status_object.at("status_str").get<std::string>() };
                        if (status_str == "error")
                        {
                            hermit::ThrowException(ComfyUiGenerationException{} << error_info::Description{ "ComfyUI generation failed on server" });
                        }
                    }
                    catch (const nlohmann::json::out_of_range&)
                    {
                        ;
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
                        break;
                    }
                }
                catch (const nlohmann::json::out_of_range&)
                {
                    continue;
                }
            }

            return target_files;
        }

        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config& cfg, std::string_view prompt_id, const public_api::HttpExecutor& executor, const WaitFunction& wait)
        {
            return ReceiveGeneratedFileInfo(cfg, prompt_id, public_api::MakeTcpExecutor(executor), wait);
        }

        std::vector<GeneratedFileInfo> ReceiveGeneratedFileInfo(const Config& cfg, std::string_view prompt_id, const public_api::HttpExecutor& executor)
        {
            return ReceiveGeneratedFileInfo(cfg, prompt_id, executor,
                [](std::chrono::milliseconds duration) { std::this_thread::sleep_for(duration); });
        }
    } // namespace cu
} // namespace hermit
