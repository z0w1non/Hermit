#include <chrono>
#include <filesystem>
#include <ios>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "log.hpp"
#include "public_http_adapter.hpp"
#include "sd_api.hpp"
#include "sd_tcp_api.hpp"
#include "string_utils.hpp"

namespace hermit
{
    namespace sd
    {
        std::string SendRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt)
        {
            Tcp transport;
            return SendRequest(cfg, prompt, negative_prompt,
                [&transport, &cfg](std::string_view host, std::string_view port, const Tcp::Request& request)
                {
                    transport.expires_after(std::chrono::seconds{ cfg.timeout_connect }).Connect(host, port);
                    return transport.expires_after(std::chrono::seconds{ cfg.timeout_request }).PerformRequest(request);
                });
        }

        std::string SendRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt,
            const Tcp::RequestExecutor& executor)
        {
            return SendRequest(cfg, prompt, negative_prompt, executor,
                [](const std::filesystem::path& path, std::ios_base::openmode mode)
                {
                    return filesystem::ReadFileToString(path, mode);
                });
        }

        std::string SendRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt,
            const Tcp::RequestExecutor& executor, const filesystem::FileReader& reader)
        {
            const std::string_view host{ cfg.stable_diffusion.host };
            const std::string_view port{ cfg.stable_diffusion.port };
            const nlohmann::json json = MakeRequest(cfg, prompt, negative_prompt, reader);
            const std::string request_body{ json.dump() };
            HERMIT_LOG(debug) << "Sending HTTP request body (" << request_body.size() << " bytes)";

            const std::string target{ StableDiffusionModeToTarget(cfg.stable_diffusion.mode, cfg) };
            Tcp::Request request{ Tcp::MakePostJsonRequest(host, target, request_body) };
            public_api::AddHttpHeaders(cfg.http_headers, request);
            request.prepare_payload();

            const Tcp::Response response{ executor(host, port, request) };
            Tcp::EnsureSuccess(response);
            HERMIT_LOG(trace) << "Received HTTP response body (" << response.body().size() << " bytes)";
            const nlohmann::json response_json = nlohmann::json::parse(response.body());
            const std::string& base64_image_data{ response_json.at("images").at(0).get_ref<const std::string&>() };
            if (base64_image_data.empty())
            {
                hermit::ThrowException(ImageGenerationException{} << error_info::Description{ "No image data found in the response" });
            }
            return string_utils::Base64Decode(base64_image_data);
        }
    }
}
