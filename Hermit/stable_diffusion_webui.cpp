#include <algorithm>
#include <charconv>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/url.hpp>
#include <nlohmann/json.hpp>

#include "generation.hpp"
#include "filesystem.hpp"
#include "tcp.hpp"
#include "log.hpp"
#include "errors.hpp"
#include "string_utils.hpp"
#include "public_http_adapter.hpp"

namespace hermit
{
    namespace sd
    {
        // unused
        std::string MakePngParameters(const StableDiffusionParameters& parameters, std::string_view prompt, std::string_view negative_prompt)
        {
            std::ostringstream oss;
            oss
                << prompt << '\n'
                << "Negative prompt: " << negative_prompt << '\n'
                << "Steps: " << parameters.common.steps << ", "
                << "Sampler: " << parameters.common.sampler_name << ", "
                << "CFG scale: " << parameters.common.cfg_scale << ", "
                << "Seed: " << parameters.common.seed << ", "
                << "Size: " << parameters.common.width << "x" << parameters.common.height << ", "
                //<< "Model hash: "
                << "Denoising strength: " << parameters.common.denoising_strength << ", "
                << "Hires upscale: " << parameters.txt2img.hr_scale << ", "
                << "Hires steps: " << parameters.txt2img.hr_second_pass_steps << ", "
                << "Hires upscaler: " << parameters.txt2img.hr_upscaler
                << std::flush;
            return oss.str();
        }

        nlohmann::json MakeTxt2ImgRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt)
        {
            nlohmann::json json(cfg.stable_diffusion.txt2img);
            if (!cfg.stable_diffusion.txt2img.firstpass_image.empty())
            {
                json["firstpass_image"] = filesystem::ImagePathToBase64EncodedString(cfg.stable_diffusion.txt2img.firstpass_image, cfg);
            }
            return json;
        }

        static nlohmann::json MakeTxt2ImgRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt, const filesystem::FileReader& reader)
        {
            nlohmann::json json(cfg.stable_diffusion.txt2img);
            if (!cfg.stable_diffusion.txt2img.firstpass_image.empty())
            {
                const auto image{ ImageInfo::FromFile(cfg.stable_diffusion.txt2img.firstpass_image, cfg, reader) };
                json["firstpass_image"] = image.base64_image;
            }
            return json;
        }

        nlohmann::json MakeImg2ImgRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt)
        {
            nlohmann::json json(cfg.stable_diffusion.img2img);
            if (cfg.stable_diffusion.img2img.seed_resize_from_h == -1)
            {
                json["seed_resize_from_h"] = cfg.stable_diffusion.common.seed_resize_from_h;
            }
            if (cfg.stable_diffusion.img2img.seed_resize_from_w == -1)
            {
                json["seed_resize_from_w"] = cfg.stable_diffusion.common.seed_resize_from_w;
            }
            json["init_images"] = filesystem::ImagePathsToBase64EncodedStrings(cfg.stable_diffusion.img2img.init_images, cfg);
            json["mask"] = filesystem::ImagePathToBase64EncodedString(cfg.stable_diffusion.img2img.mask, cfg);
            json["latent_mask"] = filesystem::ImagePathToBase64EncodedString(cfg.stable_diffusion.img2img.latent_mask, cfg);
            return json;
        }

        static nlohmann::json MakeImg2ImgRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt, const filesystem::FileReader& reader)
        {
            nlohmann::json json(cfg.stable_diffusion.img2img);
            if (cfg.stable_diffusion.img2img.seed_resize_from_h == -1)
            {
                json["seed_resize_from_h"] = cfg.stable_diffusion.common.seed_resize_from_h;
            }
            if (cfg.stable_diffusion.img2img.seed_resize_from_w == -1)
            {
                json["seed_resize_from_w"] = cfg.stable_diffusion.common.seed_resize_from_w;
            }
            nlohmann::json images = nlohmann::json::array();
            for (const auto& path : cfg.stable_diffusion.img2img.init_images)
            {
                images.push_back(ImageInfo::FromFile(path, cfg, reader).base64_image);
            }
            json["init_images"] = std::move(images);
            json["mask"] = cfg.stable_diffusion.img2img.mask.empty() ? std::string{} : ImageInfo::FromFile(cfg.stable_diffusion.img2img.mask, cfg, reader).base64_image;
            json["latent_mask"] = cfg.stable_diffusion.img2img.latent_mask.empty() ? std::string{} : ImageInfo::FromFile(cfg.stable_diffusion.img2img.latent_mask, cfg, reader).base64_image;
            return json;
        }

        static void ApplyGenerationOptions(const Config& cfg, nlohmann::json& request)
        {
            if (cfg.stable_diffusion.generation_options.empty()) return;
            const nlohmann::json options = nlohmann::json::parse(cfg.stable_diffusion.generation_options);
            if (!options.is_object())
            {
                throw std::invalid_argument{ "--stable-diffusion-webui-generation-options requires a JSON object" };
            }
            request.update(options);
        }

        nlohmann::json MakeAdetailerRequest(const Config& cfg)
        {
            nlohmann::json json(nlohmann::json::object());
            nlohmann::json alwayson_scripts = nlohmann::json::object();
            nlohmann::json adetailer = nlohmann::json::object();
            nlohmann::json object = nlohmann::json::object();
            object["ad_model"] = cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_model;
            if (!cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_prompt.empty())
            {
                object["ad_prompt"] = cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_prompt;
            }
            if (!cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_negative_prompt.empty())
            {
                object["ad_negative_prompt"] = cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_negative_prompt;
            }
            adetailer["args"] = { true, false, object };
            alwayson_scripts["ADetailer"] = adetailer;
            json["alwayson_scripts"] = alwayson_scripts;
            return json;
        }

        nlohmann::json MakeAbgRemoverRequest()
        {
            nlohmann::json json(nlohmann::json::object());
            json["script_name"] = "abg remover";
            json["script_args"] =
            {
                false,
                false,
                false,
                "#000000",
                false
            };
            return json;
        }

        static void ApplyScriptOptions(const Config& cfg, nlohmann::json& request)
        {
            const bool has_script_name{ !cfg.stable_diffusion.common.script_name.empty() };
            const bool has_script_args{ !cfg.stable_diffusion.common.script_args.is_null() };
            if (cfg.stable_diffusion.abg_remover_enable && (has_script_name || has_script_args))
            {
                throw std::invalid_argument{ "--stable-diffusion-webui-abg-remover-enable cannot be combined with --stable-diffusion-webui-script-name or --stable-diffusion-webui-script-args" };
            }
            if (cfg.stable_diffusion.abg_remover_enable)
            {
                request.update(MakeAbgRemoverRequest());
            }
            else
            {
                if (has_script_name) request["script_name"] = cfg.stable_diffusion.common.script_name;
                if (has_script_args) request["script_args"] = cfg.stable_diffusion.common.script_args;
            }
        }

        nlohmann::json MakeRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt)
        {
            nlohmann::json json(cfg.stable_diffusion.common);

            json["prompt"] = prompt;
            json["negative_prompt"] = negative_prompt;

            if (!cfg.stable_diffusion.common.sampler_name.empty())
            {
                json["sampler_name"] = cfg.stable_diffusion.common.sampler_name;
            }

            if (!cfg.stable_diffusion.common.sampler_index.empty())
            {
                json["sampler_index"] = cfg.stable_diffusion.common.sampler_index;
            }

            if (cfg.stable_diffusion.mode == StableDiffusionMode::kTxt2img)
            {
                json.update(MakeTxt2ImgRequest(cfg, prompt, negative_prompt));
            }
            else if (cfg.stable_diffusion.mode == StableDiffusionMode::kImg2img)
            {
                json.update(MakeImg2ImgRequest(cfg, prompt, negative_prompt));
            }

            if (cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.ad_enable)
            {
                json.update(MakeAdetailerRequest(cfg));
            }

            ApplyScriptOptions(cfg, json);

            ApplyGenerationOptions(cfg, json);

            return json;
        }

        nlohmann::json MakeRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt, const filesystem::FileReader& reader)
        {
            nlohmann::json json(cfg.stable_diffusion.common);
            json["prompt"] = prompt;
            json["negative_prompt"] = negative_prompt;
            if (!cfg.stable_diffusion.common.sampler_name.empty()) json["sampler_name"] = cfg.stable_diffusion.common.sampler_name;
            if (!cfg.stable_diffusion.common.sampler_index.empty()) json["sampler_index"] = cfg.stable_diffusion.common.sampler_index;
            if (cfg.stable_diffusion.mode == StableDiffusionMode::kTxt2img)
            {
                json.update(MakeTxt2ImgRequest(cfg, prompt, negative_prompt, reader));
            }
            else if (cfg.stable_diffusion.mode == StableDiffusionMode::kImg2img)
            {
                json.update(MakeImg2ImgRequest(cfg, prompt, negative_prompt, reader));
            }
            if (cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.ad_enable)
            {
                json.update(MakeAdetailerRequest(cfg));
            }
            ApplyScriptOptions(cfg, json);
            ApplyGenerationOptions(cfg, json);
            return json;
        }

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

        std::string SendRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt, const Tcp::RequestExecutor& executor)
        {
            return SendRequest(cfg, prompt, negative_prompt, executor, [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            });
        }

        std::string SendRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt, const Tcp::RequestExecutor& executor, const filesystem::FileReader& reader)
        {
            const std::string_view host{ cfg.stable_diffusion.host };
            const std::string_view port{ cfg.stable_diffusion.port };

            const nlohmann::json json = MakeRequest(cfg, prompt, negative_prompt, reader);
            const std::string request_body{ json.dump() };
            HERMIT_LOG(info) << "Send JSON\n```\n" << request_body << "\n```";

            const std::string target{ StableDiffusionModeToTarget(cfg.stable_diffusion.mode, cfg) };
            Tcp::Request request{ Tcp::MakePostJsonRequest(host, target, request_body) };
            public_api::AddHttpHeaders(cfg.http_headers, request);
            request.prepare_payload();

            const Tcp::Response response{ executor(host, port, request) };
            Tcp::EnsureSuccess(response);
            HERMIT_LOG(trace) << "Receive JSON\n```\n" << response.body() << "\n```";

            nlohmann::json response_json = nlohmann::json::parse(response.body());

            const std::string base64_image_data{ response_json.at("images").at(0).get<std::string>() };

            if (base64_image_data.empty())
            {
                hermit::ThrowException(ImageGenerationException{} << error_info::Description{ "No image data found in the response" });
            }

            const std::string decoded_image{ string_utils::Base64Decode(base64_image_data) };

            return decoded_image;
        }

        static std::map<std::string, std::string> ParseApiHeaders(std::string_view configured_headers);

        std::string SendRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt, const public_api::HttpExecutor& executor)
        {
            return SendRequest(cfg, prompt, negative_prompt, executor, [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            });
        }



        std::string SendRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt, const public_api::HttpExecutor& executor, const filesystem::FileReader& reader)
        {
            const nlohmann::json json = MakeRequest(cfg, prompt, negative_prompt, reader);
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.stable_diffusion.host, cfg.stable_diffusion.port, StableDiffusionModeToTarget(cfg.stable_diffusion.mode, cfg), json.dump(), std::move(options)) };
            request.headers = ParseApiHeaders(cfg.http_headers);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            const nlohmann::json response_json = nlohmann::json::parse(response.body);
            const std::string base64_image_data{ response_json.at("images").at(0).get<std::string>() };
            if (base64_image_data.empty()) hermit::ThrowException(ImageGenerationException{} << error_info::Description{ "No image data found in the response" });
            return string_utils::Base64Decode(base64_image_data);
        }

        static std::string NormalizeGradioPathPrefix(std::string_view configured_path_prefix);

        std::string ManageApi(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            using public_api::HttpMethod;
            const std::string& action{ cfg.stable_diffusion.api_action };
            std::string target;
            std::string body;
            HttpMethod method{ HttpMethod::kPost };
            if (action == "progress")
            {
                target = "/sdapi/v1/progress";
                method = HttpMethod::kGet;
                if (!cfg.stable_diffusion.api_options.empty())
                {
                    const nlohmann::json options = nlohmann::json::parse(cfg.stable_diffusion.api_options);
                    if (!options.is_object() || (options.size() > 1) || (options.contains("skip_current_image") && !options.at("skip_current_image").is_boolean()))
                    {
                        throw std::invalid_argument{ "sd progress options must be an object containing only boolean skip_current_image" };
                    }
                    if (options.contains("skip_current_image"))
                    {
                        boost::urls::url query;
                        query.set_path(target);
                        query.params().append({ "skip_current_image", options.at("skip_current_image").get<bool>() ? "true" : "false" });
                        target = std::string{ query.encoded_target() };
                    }
                }
            }
            else if (action == "routes")
            {
                target = "/openapi.json";
                method = HttpMethod::kGet;
                if (!cfg.stable_diffusion.api_options.empty()) throw std::invalid_argument{ "stable-diffusion-api routes does not accept --stable-diffusion-api-options" };
            }
            else if (action == "gradio-info")
            {
                target = NormalizeGradioPathPrefix(cfg.stable_diffusion.api_gradio_path_prefix) + "/info";
                method = HttpMethod::kGet;
                if (!cfg.stable_diffusion.api_options.empty())
                {
                    const nlohmann::json gradio_options = nlohmann::json::parse(cfg.stable_diffusion.api_options);
                    if (!gradio_options.is_object() || gradio_options.size() > 1
                        || (gradio_options.contains("serialize") && !gradio_options.at("serialize").is_boolean()))
                    {
                        throw std::invalid_argument{ "stable-diffusion-api gradio-info options must contain only boolean serialize" };
                    }
                    if (gradio_options.contains("serialize"))
                    {
                        target += gradio_options.at("serialize").get<bool>() ? "?serialize=true" : "?serialize=false";
                    }
                }
            }
            else if (action == "gradio-queue-status")
            {
                target = NormalizeGradioPathPrefix(cfg.stable_diffusion.api_gradio_path_prefix) + "/queue/status";
                method = HttpMethod::kGet;
                if (!cfg.stable_diffusion.api_options.empty())
                    throw std::invalid_argument{ "stable-diffusion-api gradio-queue-status does not accept --stable-diffusion-api-options" };
            }
            else if (action == "gradio-startup-events")
            {
                target = NormalizeGradioPathPrefix(cfg.stable_diffusion.api_gradio_path_prefix) + "/startup-events";
                method = HttpMethod::kGet;
                if (!cfg.stable_diffusion.api_options.empty())
                    throw std::invalid_argument{ "stable-diffusion-api gradio-startup-events does not accept --stable-diffusion-api-options" };
            }
            else if (action == "gradio-reset")
            {
                target = NormalizeGradioPathPrefix(cfg.stable_diffusion.api_gradio_path_prefix) + "/reset";
                method = HttpMethod::kPost;
                const nlohmann::json reset_options = nlohmann::json::parse(cfg.stable_diffusion.api_options);
                if (!reset_options.is_object() || reset_options.size() != 2
                    || !reset_options.contains("session_hash") || !reset_options.at("session_hash").is_string()
                    || reset_options.at("session_hash").get_ref<const std::string&>().empty()
                    || !reset_options.contains("fn_index") || !reset_options.at("fn_index").is_number_integer()
                    || reset_options.at("fn_index") < 0)
                {
                    throw std::invalid_argument{ "stable-diffusion-api gradio-reset requires session_hash and non-negative fn_index" };
                }
                body = reset_options.dump();
            }
            else if (action == "pending-tasks" || action == "quicksettings-hint" || action == "ping"
                || action == "profile-startup" || action == "sysinfo" || action == "sysinfo-download")
            {
                target = "/internal/" + action;
                method = HttpMethod::kGet;
                if (!cfg.stable_diffusion.api_options.empty()) throw std::invalid_argument{ "stable-diffusion-api " + action + " does not accept --stable-diffusion-api-options" };
            }
            else if (action == "internal-progress")
            {
                target = "/internal/progress";
                const nlohmann::json options = nlohmann::json::parse(cfg.stable_diffusion.api_options);
                if (!options.is_object()) throw std::invalid_argument{ "stable-diffusion-api internal-progress requires a JSON object" };
                body = options.dump();
            }
            else if (action == "options")
            {
                target = "/sdapi/v1/options";
                method = HttpMethod::kGet;
                if (!cfg.stable_diffusion.api_options.empty())
                {
                    throw std::invalid_argument{ "stable-diffusion-api options does not accept --stable-diffusion-api-options" };
                }
            }
            else if (action == "options-set")
            {
                target = "/sdapi/v1/options";
                const nlohmann::json request_options = nlohmann::json::parse(cfg.stable_diffusion.api_options);
                if (!request_options.is_object() || request_options.empty())
                {
                    throw std::invalid_argument{ "stable-diffusion-api options-set requires a non-empty JSON object in --stable-diffusion-api-options" };
                }
                body = request_options.dump();
            }
            else if (action == "create-embedding" || action == "create-hypernetwork"
                || action == "train-embedding" || action == "train-hypernetwork")
            {
                const nlohmann::json request_options = nlohmann::json::parse(cfg.stable_diffusion.api_options);
                if (!request_options.is_object() || request_options.empty())
                {
                    throw std::invalid_argument{ "stable-diffusion-api " + action + " requires a non-empty JSON object in --stable-diffusion-api-options" };
                }
                const bool is_create{ action.starts_with("create-") };
                const std::string operation{ is_create ? "create/" : "train/" };
                const std::string resource{ action.ends_with("embedding") ? "embedding" : "hypernetwork" };
                target = "/sdapi/v1/" + operation + resource;
                body = request_options.dump();
            }
            else if (action == "cmd-flags" || action == "samplers" || action == "schedulers" || action == "upscalers"
                || action == "latent-upscale-modes" || action == "stable-diffusion-webui-models" || action == "stable-diffusion-webui-vae" || action == "hypernetworks"
                || action == "face-restorers" || action == "realesrgan-models" || action == "prompt-styles" || action == "embeddings"
                || action == "memory" || action == "scripts" || action == "script-info" || action == "extensions")
            {
                target = "/sdapi/v1/" + action;
                method = HttpMethod::kGet;
                if (!cfg.stable_diffusion.api_options.empty())
                {
                    throw std::invalid_argument{ "stable-diffusion-api " + action + " does not accept --stable-diffusion-api-options" };
                }
            }
            else if (action == "refresh-embeddings" || action == "refresh-checkpoints" || action == "refresh-vae")
            {
                target = "/sdapi/v1/" + action;
                if (!cfg.stable_diffusion.api_options.empty())
                {
                    throw std::invalid_argument{ "stable-diffusion-api " + action + " does not accept --stable-diffusion-api-options" };
                }
            }
            else if (action == "unload-checkpoint" || action == "reload-checkpoint"
                || action == "server-kill" || action == "server-restart" || action == "server-stop")
            {
                target = "/sdapi/v1/" + action;
                if (!cfg.stable_diffusion.api_options.empty())
                {
                    throw std::invalid_argument{ "stable-diffusion-api " + action + " does not accept --stable-diffusion-api-options" };
                }
            }
            else if (action == "interrogate")
            {
                target = "/sdapi/v1/interrogate";
                const nlohmann::json options = nlohmann::json::parse(cfg.stable_diffusion.api_options);
                if (!options.is_object() || !options.contains("image") || !options.at("image").is_string()
                    || options.at("image").get_ref<const std::string&>().empty() || !options.contains("model")
                    || !options.at("model").is_string() || (options.at("model") != "clip" && options.at("model") != "deepdanbooru"))
                {
                    throw std::invalid_argument{ "sd interrogate requires --stable-diffusion-api-options with image and model (clip or deepdanbooru)" };
                }
                body = options.dump();
            }
            else if (action == "extra-single-image" || action == "extra-batch-images" || action == "png-info")
            {
                const nlohmann::json request_options = nlohmann::json::parse(cfg.stable_diffusion.api_options);
                if (!request_options.is_object())
                {
                    throw std::invalid_argument{ "Stable Diffusion API options must be a JSON object" };
                }
                const std::string image_key{ action == "extra-batch-images" ? "imageList" : "image" };
                if (!request_options.contains(image_key) || (action == "extra-batch-images"
                    ? !request_options.at(image_key).is_array() : !request_options.at(image_key).is_string()))
                {
                    throw std::invalid_argument{ "Stable Diffusion API options require " + image_key };
                }
                target = action == "extra-single-image" ? "/sdapi/v1/extra-single-image"
                    : action == "extra-batch-images" ? "/sdapi/v1/extra-batch-images" : "/sdapi/v1/png-info";
                body = request_options.dump();
            }
            else if (action == "interrupt") target = "/sdapi/v1/interrupt";
            else if (action == "skip") target = "/sdapi/v1/skip";
            else throw std::invalid_argument{ "unsupported Stable Diffusion API action: " + action };

            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.stable_diffusion.host, cfg.stable_diffusion.port, target, std::move(body), std::move(options)) };
            request.method = method;
            request.headers = ParseApiHeaders(cfg.http_headers);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (action == "gradio-info")
            {
                const nlohmann::json info = nlohmann::json::parse(response.body);
                if (!info.is_object() || !info.contains("named_endpoints") || !info.at("named_endpoints").is_object()
                    || !info.contains("unnamed_endpoints") || !info.at("unnamed_endpoints").is_object())
                {
                    throw std::invalid_argument{ "Gradio /info response must contain named_endpoints and unnamed_endpoints objects" };
                }
                for (const std::string_view endpoint_group : { "named_endpoints", "unnamed_endpoints" })
                {
                    for (const auto& endpoint_entry : info.at(endpoint_group).items())
                    {
                        const nlohmann::json& endpoint{ endpoint_entry.value() };
                        if (!endpoint.is_object() || !endpoint.contains("parameters") || !endpoint.at("parameters").is_array()
                            || !endpoint.contains("returns") || !endpoint.at("returns").is_array())
                        {
                            throw std::invalid_argument{ "Gradio /info endpoint entries must contain parameters and returns arrays" };
                        }
                    }
                }
                return info.dump();
            }
            if (action == "gradio-queue-status")
            {
                const nlohmann::json status = nlohmann::json::parse(response.body);
                if (!status.is_object() || !status.contains("queue_size") || !status.at("queue_size").is_number_integer()
                    || status.at("queue_size") < 0 || !status.contains("queue_eta") || !status.at("queue_eta").is_number()
                    || status.at("queue_eta") < 0)
                {
                    throw std::invalid_argument{ "Gradio /queue/status response must contain a non-negative queue_size and queue_eta" };
                }
                if (status.contains("msg") && (!status.at("msg").is_string() || status.at("msg") != "estimation"))
                    throw std::invalid_argument{ "Gradio /queue/status msg must be estimation" };
                for (const std::string_view field : { "rank", "avg_event_process_time", "avg_event_concurrent_process_time", "rank_eta" })
                {
                    if (!status.contains(field) || status.at(field).is_null()) continue;
                    const nlohmann::json& value{ status.at(field) };
                    if (!value.is_number() || value < 0 || (field == "rank" && !value.is_number_integer()))
                        throw std::invalid_argument{ "Gradio /queue/status optional metrics must be non-negative numbers" };
                }
                return status.dump();
            }
            if (action == "gradio-startup-events")
            {
                const nlohmann::json startup_events = nlohmann::json::parse(response.body);
                if (!startup_events.is_boolean())
                    throw std::invalid_argument{ "Gradio /startup-events response must be a boolean" };
                return startup_events.dump();
            }
            if (action == "gradio-reset")
            {
                const nlohmann::json reset_result = nlohmann::json::parse(response.body);
                if (!reset_result.is_object() || !reset_result.contains("success") || !reset_result.at("success").is_boolean())
                    throw std::invalid_argument{ "Gradio /reset response must contain a boolean success" };
                return reset_result.dump();
            }
            return response.body;
        }

        public_api::HttpResponseData MakeApiRequest(const Config& cfg, const public_api::HttpExecutor& executor)
        {
            return MakeApiRequest(cfg, executor, [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            });
        }

        static std::map<std::string, std::string> ParseApiHeaders(std::string_view configured_headers)
        {
            std::map<std::string, std::string> parsed_headers{};
            if (configured_headers.empty()) return parsed_headers;
            const nlohmann::json headers = nlohmann::json::parse(configured_headers);
            if (!headers.is_object()) throw std::invalid_argument{ "stable-diffusion-api request headers must be a JSON object of string values" };
            const std::string token_characters{ "!#$%&'*+-.^_`|~" };
            for (const auto& [name, value] : headers.items())
            {
                const bool valid_name{ !name.empty() && std::all_of(name.begin(), name.end(), [&](unsigned char character)
                {
                    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                        || (character >= '0' && character <= '9') || token_characters.find(static_cast<char>(character)) != std::string::npos;
                }) };
                std::string normalized_name{ name };
                std::transform(normalized_name.begin(), normalized_name.end(), normalized_name.begin(), [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                });
                if (!valid_name || normalized_name == "host" || normalized_name == "content-length"
                    || normalized_name == "transfer-encoding" || normalized_name == "connection" || normalized_name == "content-type"
                    || !value.is_string())
                {
                    throw std::invalid_argument{ "stable-diffusion-api request contains an invalid, reserved, or non-string header" };
                }
                const std::string header_value{ value.get<std::string>() };
                if (std::any_of(header_value.begin(), header_value.end(), [](unsigned char character)
                    { return (character < 0x20 && character != '\t') || character == 0x7f; }))
                {
                    throw std::invalid_argument{ "stable-diffusion-api request header value contains a control character" };
                }
                parsed_headers.emplace(name, header_value);
            }
            return parsed_headers;
        }

        static public_api::HttpRequestData BuildApiRequestData(const Config& cfg, const filesystem::FileReader& reader)
        {
            using public_api::HttpMethod;
            HttpMethod method;
            const std::string& method_name{ cfg.stable_diffusion.api_method };
            if (method_name == "GET") method = HttpMethod::kGet;
            else if (method_name == "POST") method = HttpMethod::kPost;
            else if (method_name == "PUT") method = HttpMethod::kPut;
            else if (method_name == "PATCH") method = HttpMethod::kPatch;
            else if (method_name == "DELETE") method = HttpMethod::kDelete;
            else if (method_name == "HEAD") method = HttpMethod::kHead;
            else if (method_name == "OPTIONS") method = HttpMethod::kOptions;
            else throw std::invalid_argument{ "stable-diffusion-api request method must be GET, POST, PUT, PATCH, DELETE, HEAD, or OPTIONS" };

            const std::string& path{ cfg.stable_diffusion.api_path };
            const std::string decoded_path{ boost::urls::pct_string_view{ path }.decode() };
            const std::size_t file_route_position{ decoded_path.find("/file=") };
            const bool is_gradio_file_route{ file_route_position != std::string::npos };
            const std::string_view file_route_path{ is_gradio_file_route
                ? std::string_view{ decoded_path }.substr(file_route_position + 6) : std::string_view{} };
            const bool has_dot_segment{ [&decoded_path]
            {
                std::size_t segment_start{};
                while (segment_start <= decoded_path.size())
                {
                    const std::size_t segment_end{ decoded_path.find_first_of("/\\", segment_start) };
                    const std::string_view segment{ decoded_path.data() + segment_start,
                        (segment_end == std::string::npos ? decoded_path.size() : segment_end) - segment_start };
                    if (segment == "." || segment == "..") return true;
                    if (segment_end == std::string::npos) break;
                    segment_start = segment_end + 1;
                }
                return false;
            }() };
            if (path.empty() || path.front() != '/' || path.find('#') != std::string::npos
                || path.find('\\') != std::string::npos || (decoded_path.find('\\') != std::string::npos && !is_gradio_file_route)
                || path.starts_with("//") || decoded_path.starts_with("//") || has_dot_segment
                || (is_gradio_file_route && (file_route_path.starts_with("//") || file_route_path.starts_with("\\\\")))
                || std::any_of(path.begin(), path.end(), [](unsigned char character)
                    { return character <= 0x20 || character == 0x7f; }))
            {
                throw std::invalid_argument{ "stable-diffusion-api request path must be an absolute local path without traversal or fragment" };
            }
            if (!cfg.stable_diffusion.api_options.empty() && !cfg.stable_diffusion.api_body_file.empty())
            {
                throw std::invalid_argument{ "stable-diffusion-api request accepts either --stable-diffusion-api-options or --stable-diffusion-api-body-file, not both" };
            }
            std::string body;
            if (!cfg.stable_diffusion.api_body_file.empty())
            {
                const std::filesystem::path body_path{ filesystem::StringToPathByConfig(cfg.stable_diffusion.api_body_file, cfg) };
                body = filesystem::ReadFileToString(body_path, std::ios::binary, reader);
            }
            else if (!cfg.stable_diffusion.api_options.empty())
            {
                const nlohmann::json options = nlohmann::json::parse(cfg.stable_diffusion.api_options);
                if (!options.is_object() && !options.is_array())
                {
                    throw std::invalid_argument{ "stable-diffusion-api request body must be a JSON object or array" };
                }
                body = options.dump();
            }
            public_api::HttpTransportOptions options;
            options.connect_timeout = std::chrono::seconds{ cfg.timeout_connect };
            options.request_timeout = std::chrono::seconds{ cfg.timeout_request };
            public_api::HttpRequestData request{ public_api::MakeHttpRequestData(
                cfg.stable_diffusion.host, cfg.stable_diffusion.port, path, std::move(body), std::move(options)) };
            request.method = method;
            if (!cfg.stable_diffusion.api_content_type.empty())
            {
                if (std::any_of(cfg.stable_diffusion.api_content_type.begin(), cfg.stable_diffusion.api_content_type.end(), [](unsigned char character)
                    { return character < 0x20 || character == 0x7f; }))
                {
                    throw std::invalid_argument{ "stable-diffusion-api request Content-Type contains a control character" };
                }
                request.content_type = cfg.stable_diffusion.api_content_type;
            }
            request.headers = ParseApiHeaders(cfg.http_headers);
            return request;
        }

        public_api::HttpResponseData MakeApiRequest(const Config& cfg, const public_api::HttpExecutor& executor,
            const filesystem::FileReader& reader)
        {
            const public_api::HttpRequestData request{ BuildApiRequestData(cfg, reader) };
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return response;
        }

        public_api::HttpStreamResponseData StreamApiRequest(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler)
        {
            if (!executor || !handler) throw std::invalid_argument{ "stable-diffusion-api stream executor and handler are required" };
            const filesystem::FileReader reader{ [](const std::filesystem::path& path, std::ios_base::openmode mode)
            {
                return filesystem::ReadFileToString(path, mode);
            } };
            const public_api::HttpRequestData request{ BuildApiRequestData(cfg, reader) };
            const public_api::HttpStreamResponseData response{ executor(request, handler) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false });
            return response;
        }

        void PerformApiWebsocket(const Config& cfg, const public_api::WebsocketExecutor& executor,
            const filesystem::FileReader& reader, const public_api::WebsocketMessageHandler& handler)
        {
            if (!executor || !reader || !handler)
                throw std::invalid_argument{ "stable-diffusion-api websocket executor, file reader, and handler are required" };
            if (cfg.stable_diffusion.api_method != "GET" || !cfg.stable_diffusion.api_options.empty() || !cfg.stable_diffusion.api_body_file.empty()
                || !cfg.stable_diffusion.api_content_type.empty())
            {
                throw std::invalid_argument{ "stable-diffusion-api websocket requires GET and does not accept an HTTP request body or Content-Type" };
            }
            if (cfg.stable_diffusion.api_websocket_receive_count <= 0)
                throw std::invalid_argument{ "stable-diffusion-api websocket requires a positive receive count" };
            for (const std::string& message : cfg.stable_diffusion.api_websocket_messages)
            {
                const nlohmann::json event = nlohmann::json::parse(message);
                if (!event.is_object()) throw std::invalid_argument{ "stable-diffusion-api WebSocket messages must be JSON objects" };
            }
            const public_api::HttpRequestData request{ BuildApiRequestData(cfg, reader) };
            constexpr std::string_view kReservedHeaders[]{
                "host", "connection", "content-length", "transfer-encoding", "content-type", "upgrade",
                "sec-websocket-key", "sec-websocket-version", "sec-websocket-accept", "sec-websocket-protocol",
                "sec-websocket-extensions"
            };
            for (const auto& header : request.headers)
            {
                std::string normalized_name{ header.first };
                std::transform(normalized_name.begin(), normalized_name.end(), normalized_name.begin(), [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                });
                if (std::find(std::begin(kReservedHeaders), std::end(kReservedHeaders), normalized_name) != std::end(kReservedHeaders))
                    throw std::invalid_argument{ "stable-diffusion-api websocket contains a reserved WebSocket header" };
            }
            auto outgoing_messages{ public_api::MakeWebsocketTextFrames(cfg.stable_diffusion.api_websocket_messages) };
            for (const std::string& file : cfg.stable_diffusion.api_websocket_binary_files)
            {
                const std::filesystem::path path{ filesystem::StringToPathByConfig(file, cfg) };
                outgoing_messages.push_back({ filesystem::ReadFileToString(path, std::ios::binary, reader), true });
            }
            executor(request, outgoing_messages,
                static_cast<std::size_t>(cfg.stable_diffusion.api_websocket_receive_count), handler);
        }

        static bool GradioSupportsQueuedWebsocket(const nlohmann::json& config)
        {
            const auto queue_iterator{ config.find("enable_queue") };
            if (queue_iterator == config.end()) return false;
            if (!queue_iterator->is_boolean()) throw std::invalid_argument{ "Gradio /config enable_queue must be a boolean" };
            if (!queue_iterator->get<bool>()) return false;
            const auto version_iterator{ config.find("version") };
            if (version_iterator == config.end() || !version_iterator->is_string()) return false;
            const std::string version{ version_iterator->get<std::string>() };
            const std::size_t separator{ version.find('.') };
            if (separator == std::string::npos) return false;
            int major{};
            const auto major_result{ std::from_chars(version.data(), version.data() + separator, major) };
            if (major_result.ec != std::errc{} || major_result.ptr != version.data() + separator) return false;
            const std::size_t minor_end{ version.find('.', separator + 1) };
            const std::string_view minor_text{ version.data() + separator + 1,
                (minor_end == std::string::npos ? version.size() : minor_end) - separator - 1 };
            int minor{};
            const auto minor_result{ std::from_chars(minor_text.data(), minor_text.data() + minor_text.size(), minor) };
            if (minor_result.ec != std::errc{} || minor_result.ptr != minor_text.data() + minor_text.size()) return false;
            return major > 3 || (major == 3 && minor >= 2);
        }

        static std::string NormalizeGradioPathPrefix(std::string_view configured_path_prefix)
        {
            std::string path_prefix{ configured_path_prefix };
            if (!path_prefix.empty())
            {
                if (path_prefix.front() != '/' || path_prefix.starts_with("//")
                    || path_prefix.find_first_of("?#\\") != std::string::npos
                    || std::any_of(path_prefix.begin(), path_prefix.end(), [](unsigned char character)
                        { return character <= 0x20 || character == 0x7f; }))
                {
                    throw std::invalid_argument{ "stable-diffusion-api gradio path prefix must be a local absolute path without query or fragment" };
                }
                while (path_prefix.size() > 1 && path_prefix.back() == '/') path_prefix.pop_back();
                if (path_prefix == "/") path_prefix.clear();
            }
            return path_prefix;
        }

        static std::string MakeGradioSessionHash(std::string_view configured_session_hash)
        {
            if (!configured_session_hash.empty())
            {
                const bool valid{ std::all_of(configured_session_hash.begin(), configured_session_hash.end(), [](unsigned char character)
                {
                    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                        || (character >= '0' && character <= '9') || character == '-' || character == '_';
                }) };
                if (!valid) throw std::invalid_argument{ "stable-diffusion-api gradio session hash may contain only letters, digits, hyphen, and underscore" };
                return std::string{ configured_session_hash };
            }
            std::random_device random_device{};
            std::uniform_int_distribution<unsigned int> digit{ 0U, 15U };
            constexpr char kHexDigits[]{ "0123456789abcdef" };
            std::string session_hash{};
            session_hash.reserve(32);
            for (int index{}; index < 32; ++index) session_hash.push_back(kHexDigits[digit(random_device)]);
            return session_hash;
        }

        static std::string EncodeGradioFilePath(std::string_view path)
        {
            if (path.empty() || path.starts_with("//") || path.starts_with("\\\\") || path.find("://") != std::string_view::npos)
                throw std::invalid_argument{ "Gradio output file path must identify a local server file" };
            std::size_t segment_start{};
            while (segment_start <= path.size())
            {
                const std::size_t segment_end{ path.find_first_of("/\\", segment_start) };
                const std::string_view segment{ path.data() + segment_start,
                    (segment_end == std::string_view::npos ? path.size() : segment_end) - segment_start };
                if (segment == "." || segment == "..")
                    throw std::invalid_argument{ "Gradio output file path must not contain traversal segments" };
                if (segment_end == std::string_view::npos) break;
                segment_start = segment_end + 1;
            }
            constexpr char kHexDigits[]{ "0123456789ABCDEF" };
            std::string encoded_path{};
            for (const unsigned char character : path)
            {
                const bool unreserved{ (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                    || (character >= '0' && character <= '9') || character == '-' || character == '.' || character == '_' || character == '~' };
                if (unreserved || character == '/') encoded_path.push_back(static_cast<char>(character));
                else
                {
                    encoded_path.push_back('%');
                    encoded_path.push_back(kHexDigits[character >> 4]);
                    encoded_path.push_back(kHexDigits[character & 0x0f]);
                }
            }
            return encoded_path;
        }

        void CallGradioApi(const Config& cfg, const public_api::HttpExecutor& http_executor,
            const public_api::WebsocketSessionExecutor& websocket_executor,
            const public_api::HttpStreamExecutor& http_stream_executor,
            const public_api::WebsocketMessageHandler& handler, const filesystem::FileReader& file_reader,
            const public_api::BinaryStorage& binary_storage)
        {
            if (!http_executor || !websocket_executor || !handler)
                throw std::invalid_argument{ "stable-diffusion-api gradio HTTP executor, WebSocket executor, and handler are required" };
            if ((cfg.stable_diffusion.api_gradio_fn_index < 0 && cfg.stable_diffusion.api_gradio_api_name.empty())
                || (cfg.stable_diffusion.api_gradio_fn_index >= 0 && !cfg.stable_diffusion.api_gradio_api_name.empty()) || cfg.stable_diffusion.api_options.empty())
                throw std::invalid_argument{ "stable-diffusion-api gradio requires exactly one function index or API name and a JSON input array" };
            nlohmann::json inputs = nlohmann::json::parse(cfg.stable_diffusion.api_options);
            if (!inputs.is_array()) throw std::invalid_argument{ "stable-diffusion-api gradio inputs must be a JSON array" };

            const std::string path_prefix{ NormalizeGradioPathPrefix(cfg.stable_diffusion.api_gradio_path_prefix) };
            const std::string session_hash{ MakeGradioSessionHash(cfg.stable_diffusion.api_gradio_session_hash) };
            const filesystem::FileReader unused_reader{ [](const std::filesystem::path&, std::ios_base::openmode)
            {
                return std::string{};
            } };
            const auto make_request{ [&](std::string_view method, std::string target, std::string body, std::string content_type)
            {
                Config request_config{};
                request_config.timeout_connect = cfg.timeout_connect;
                request_config.timeout_request = cfg.timeout_request;
                request_config.http_headers = cfg.http_headers;
                request_config.stable_diffusion.host = cfg.stable_diffusion.host;
                request_config.stable_diffusion.port = cfg.stable_diffusion.port;
                request_config.stable_diffusion.api_method = method;
                request_config.stable_diffusion.api_path = std::move(target);
                request_config.stable_diffusion.api_content_type = std::move(content_type);
                if (request_config.stable_diffusion.api_content_type.starts_with("multipart/form-data; boundary="))
                    request_config.stable_diffusion.api_body_file = "gradio-upload";
                else
                    request_config.stable_diffusion.api_options = std::move(body);
                const filesystem::FileReader body_reader{ [&body](const std::filesystem::path&, std::ios_base::openmode)
                {
                    return body;
                } };
                return BuildApiRequestData(request_config, request_config.stable_diffusion.api_body_file.empty() ? unused_reader : body_reader);
            } };
            if (cfg.stable_diffusion.api_action == "gradio-call")
            {
                if (!http_stream_executor || cfg.stable_diffusion.api_gradio_api_name.empty()
                    || cfg.stable_diffusion.api_gradio_api_name.starts_with('/'))
                    throw std::invalid_argument{ "stable-diffusion-api gradio-call requires an unprefixed API name and HTTP stream executor" };
                if (!cfg.stable_diffusion.api_gradio_files.empty())
                {
                    const nlohmann::json files = nlohmann::json::parse(cfg.stable_diffusion.api_gradio_files);
                    if (!files.is_object())
                        throw std::invalid_argument{ "stable-diffusion-api gradio-call files must be a JSON object" };
                    for (const auto& [input_index_text, file_values] : files.items())
                    {
                        std::size_t input_index{};
                        const auto index_result{ std::from_chars(input_index_text.data(), input_index_text.data() + input_index_text.size(), input_index) };
                        if (input_index_text.empty() || index_result.ec != std::errc{}
                            || index_result.ptr != input_index_text.data() + input_index_text.size()
                            || input_index >= inputs.size())
                            throw std::invalid_argument{ "stable-diffusion-api gradio-call file input index is invalid or out of range" };
                        if (file_values.is_string())
                        {
                            if (file_values.get_ref<const std::string&>().empty())
                                throw std::invalid_argument{ "stable-diffusion-api gradio-call file paths must not be empty" };
                            inputs[input_index] = nlohmann::json{ { "path", file_values } };
                        }
                        else if (file_values.is_array() && !file_values.empty())
                        {
                            nlohmann::json file_array = nlohmann::json::array();
                            for (const auto& path : file_values)
                            {
                                if (!path.is_string() || path.get_ref<const std::string&>().empty())
                                    throw std::invalid_argument{ "stable-diffusion-api gradio-call file paths must be non-empty strings" };
                                file_array.push_back(nlohmann::json{ { "path", path } });
                            }
                            inputs[input_index] = std::move(file_array);
                        }
                        else
                        {
                            throw std::invalid_argument{ "stable-diffusion-api gradio-call files must map indexes to paths or non-empty path arrays" };
                        }
                    }
                }
                const auto to_utf8{ [](const std::u8string& value)
                {
                    return std::string{ reinterpret_cast<const char*>(value.data()), value.size() };
                } };
                std::vector<std::filesystem::path> local_file_paths{};
                const auto collect_local_files{ [&](auto&& self, nlohmann::json& value) -> void
                {
                    if (value.is_object())
                    {
                        const auto path_iterator{ value.find("path") };
                        if (path_iterator != value.end() && path_iterator->is_string()
                            && value.find("url") == value.end())
                        {
                            const std::string& path_text{ path_iterator->get_ref<const std::string&>() };
                            if (path_text.find("://") == std::string::npos)
                            {
                                local_file_paths.push_back(filesystem::StringToPathByConfig(path_text, cfg));
                                return;
                            }
                        }
                        for (auto iterator{ value.begin() }; iterator != value.end(); ++iterator) self(self, iterator.value());
                    }
                    else if (value.is_array())
                    {
                        for (auto& item : value) self(self, item);
                    }
                } };
                collect_local_files(collect_local_files, inputs);
                if (!local_file_paths.empty())
                {
                    if (!file_reader) throw std::invalid_argument{ "Gradio local file inputs require a file reader" };
                    const std::string boundary{ "HermitGradioUpload" + MakeGradioSessionHash({}) };
                    std::string multipart_body{};
                    for (const std::filesystem::path& path : local_file_paths)
                    {
                        const std::string original_name{ to_utf8(path.filename().u8string()) };
                        if (original_name.empty() || std::any_of(original_name.begin(), original_name.end(), [](unsigned char character)
                            { return character < 0x20 || character == 0x7f; }))
                        {
                            throw std::invalid_argument{ "Gradio upload filename is empty or contains control characters" };
                        }
                        std::string escaped_filename{};
                        for (const char character : original_name)
                        {
                            if (character == '"' || character == '\\') escaped_filename.push_back('\\');
                            escaped_filename.push_back(character);
                        }
                        multipart_body += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"files\"; filename=\""
                            + escaped_filename + "\"\r\nContent-Type: application/octet-stream\r\n\r\n";
                        multipart_body += file_reader(path, std::ios::binary);
                        multipart_body += "\r\n";
                    }
                    multipart_body += "--" + boundary + "--\r\n";
                    const public_api::HttpRequestData upload_request{ make_request("POST", path_prefix + "/gradio_api/upload",
                        std::move(multipart_body), "multipart/form-data; boundary=" + boundary) };
                    const public_api::HttpResponseData upload_response{ http_executor(upload_request) };
                    public_api::EnsureSuccess(upload_response);
                    const nlohmann::json uploaded_paths = nlohmann::json::parse(upload_response.body);
                    if (!uploaded_paths.is_array() || uploaded_paths.size() != local_file_paths.size()
                        || std::any_of(uploaded_paths.begin(), uploaded_paths.end(), [](const nlohmann::json& value)
                            { return !value.is_string() || value.get_ref<const std::string&>().empty(); }))
                    {
                        throw std::invalid_argument{ "Gradio upload response must contain one non-empty path per uploaded file" };
                    }
                    std::size_t uploaded_index{};
                    const auto replace_local_files{ [&](auto&& self, nlohmann::json& value) -> void
                    {
                        if (value.is_object())
                        {
                            const auto path_iterator{ value.find("path") };
                            if (path_iterator != value.end() && path_iterator->is_string() && value.find("url") == value.end())
                            {
                                const std::string& path_text{ path_iterator->get_ref<const std::string&>() };
                                if (path_text.find("://") == std::string::npos)
                                {
                                    value["path"] = uploaded_paths.at(uploaded_index++);
                                    return;
                                }
                            }
                            for (auto iterator{ value.begin() }; iterator != value.end(); ++iterator) self(self, iterator.value());
                        }
                        else if (value.is_array())
                        {
                            for (auto& item : value) self(self, item);
                        }
                    } };
                    replace_local_files(replace_local_files, inputs);
                    if (uploaded_index != uploaded_paths.size())
                        throw std::invalid_argument{ "Gradio local file input upload mapping is inconsistent" };
                }
                nlohmann::json request_body{ { "data", inputs } };
                if (!cfg.stable_diffusion.api_gradio_session_hash.empty())
                    request_body["session_hash"] = MakeGradioSessionHash(cfg.stable_diffusion.api_gradio_session_hash);
                const std::string encoded_api_name{ EncodeGradioFilePath(cfg.stable_diffusion.api_gradio_api_name) };
                const std::string call_path{ path_prefix + "/call/" + encoded_api_name };
                const public_api::HttpResponseData submitted{ http_executor(make_request("POST", call_path,
                    request_body.dump(), "application/json")) };
                public_api::EnsureSuccess(submitted);
                const nlohmann::json submission = nlohmann::json::parse(submitted.body);
                if (!submission.is_object() || !submission.contains("event_id") || !submission.at("event_id").is_string()
                    || submission.at("event_id").get_ref<const std::string&>().empty())
                    throw std::invalid_argument{ "Gradio call response must contain a non-empty event_id" };
                const std::string event_id{ submission.at("event_id").get<std::string>() };
                const std::string encoded_event_id{ EncodeGradioFilePath(event_id) };
                const public_api::HttpRequestData result_request{ make_request("GET", call_path + "/" + encoded_event_id, {}, {}) };
                const auto save_modern_file_outputs{ [&](nlohmann::json& output_data)
                {
                    if (cfg.stable_diffusion.api_gradio_output_dir.empty()) return;
                    if (!binary_storage) throw std::invalid_argument{ "stable-diffusion-api gradio output directory requires binary storage" };
                    std::size_t output_index{};
                    const auto save_files{ [&](auto&& self, nlohmann::json& value) -> void
                    {
                        if (value.is_array())
                        {
                            for (auto& item : value) self(self, item);
                            return;
                        }
                        if (!value.is_object()) return;
                        const auto meta{ value.find("meta") };
                        if (meta != value.end() && meta->is_object() && meta->value("_type", std::string{}) == "gradio.FileData")
                        {
                            if (!value.contains("path") || !value.at("path").is_string()
                                || !value.contains("url") || !value.at("url").is_string())
                                throw std::invalid_argument{ "Modern Gradio FileData output must contain path and url strings" };
                            const std::string& server_path{ value.at("path").get_ref<const std::string&>() };
                            const std::string& file_url{ value.at("url").get_ref<const std::string&>() };
                            std::string_view file_url_path{ file_url };
                            if (file_url_path.starts_with("https://") || file_url_path.starts_with("http://"))
                            {
                                const std::size_t authority_end{ file_url_path.find('/', file_url_path.find("://") + 3) };
                                if (authority_end == std::string_view::npos)
                                    throw std::invalid_argument{ "Modern Gradio FileData URL must contain a file route" };
                                file_url_path.remove_prefix(authority_end);
                            }
                            const std::string standard_route{ path_prefix + "/gradio_api/file=" };
                            const std::string short_route{ path_prefix + "/file=" };
                            const bool is_known_route{ file_url_path.starts_with(standard_route) || file_url_path.starts_with(short_route)
                                || file_url_path.starts_with("/c/file=") };
                            if (server_path.empty() || !is_known_route || file_url_path.find_first_of("?#\\\\") != std::string_view::npos)
                                throw std::invalid_argument{ "Modern Gradio FileData output must use a recognized Gradio file URL" };
                            const std::string_view route_prefix{ file_url_path.substr(0, file_url_path.find("file=") + 5) };
                            const public_api::HttpRequestData file_request{ make_request("GET",
                                std::string{ route_prefix } + EncodeGradioFilePath(server_path), {}, {}) };
                            const public_api::HttpResponseData file_response{ http_executor(file_request) };
                            public_api::EnsureSuccess(file_response);
                            std::string extension{ "bin" };
                            if (value.contains("orig_name") && value.at("orig_name").is_string())
                            {
                                const std::string& name{ value.at("orig_name").get_ref<const std::string&>() };
                                const std::size_t dot{ name.find_last_of('.') };
                                if (dot != std::string::npos && dot + 1 < name.size())
                                {
                                    const std::string_view candidate{ name.data() + dot + 1, name.size() - dot - 1 };
                                    if (candidate.size() <= 10 && std::all_of(candidate.begin(), candidate.end(), [](unsigned char character)
                                        { return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                                            || (character >= '0' && character <= '9'); }))
                                        extension = candidate;
                                }
                            }
                            const std::string relative_path{ cfg.stable_diffusion.api_gradio_output_dir + "/gradio-output-"
                                + std::to_string(output_index++) + "." + extension };
                            binary_storage(relative_path, file_response.body);
                            value = relative_path;
                            return;
                        }
                        for (auto iterator{ value.begin() }; iterator != value.end(); ++iterator) self(self, iterator.value());
                    } };
                    save_files(save_files, output_data);
                } };
                std::string line_buffer;
                std::string event_name;
                std::string event_data;
                std::optional<nlohmann::json> final_data;
                const auto dispatch_event{ [&]
                {
                    if (event_name.empty() && event_data.empty()) return;
                    if (final_data) throw std::invalid_argument{ "Gradio SSE stream contained events after completion" };
                    if (event_name == "heartbeat")
                    {
                        if (!event_data.empty()) throw std::invalid_argument{ "Gradio heartbeat event must not contain data" };
                    }
                    else if (event_name == "error")
                        throw std::runtime_error{ event_data.empty() ? "Gradio call failed" : event_data };
                    else if (event_name == "generating" || event_name == "complete")
                    {
                        nlohmann::json data = nlohmann::json::parse(event_data);
                        if (!data.is_array()) throw std::invalid_argument{ "Gradio SSE event data must be a JSON array" };
                        if (event_name == "complete")
                        {
                            save_modern_file_outputs(data);
                            final_data = std::move(data);
                        }
                    }
                    else throw std::invalid_argument{ "Gradio SSE stream contained an unsupported event type" };
                    event_name.clear();
                    event_data.clear();
                } };
                const public_api::HttpStreamHandler sse_handler{ [&](std::string_view chunk)
                {
                    line_buffer.append(chunk);
                    std::size_t newline{};
                    while ((newline = line_buffer.find('\n')) != std::string::npos)
                    {
                        std::string line{ line_buffer.substr(0, newline) };
                        line_buffer.erase(0, newline + 1);
                        if (!line.empty() && line.back() == '\r') line.pop_back();
                        if (line.empty()) dispatch_event();
                        else if (line.front() != ':')
                        {
                            const std::size_t separator{ line.find(':') };
                            const std::string_view field{ line.data(), separator == std::string::npos ? line.size() : separator };
                            std::string_view value{ separator == std::string::npos ? std::string_view{} : std::string_view{ line }.substr(separator + 1) };
                            if (!value.empty() && value.front() == ' ') value.remove_prefix(1);
                            if (field == "event") event_name.assign(value);
                            else if (field == "data")
                            {
                                if (!event_data.empty()) event_data.push_back('\n');
                                event_data.append(value);
                            }
                        }
                    }
                    return true;
                } };
                const public_api::HttpStreamResponseData streamed{ http_stream_executor(result_request, sse_handler) };
                if (streamed.status_code < 200 || streamed.status_code >= 300)
                    throw std::runtime_error{ "Gradio result stream returned HTTP status " + std::to_string(streamed.status_code) };
                std::string stream_content_type{ streamed.content_type };
                std::transform(stream_content_type.begin(), stream_content_type.end(), stream_content_type.begin(), [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                });
                if (!stream_content_type.starts_with("text/event-stream"))
                    throw std::invalid_argument{ "Gradio call result must use text/event-stream content type" };
                if (!line_buffer.empty())
                {
                    std::string trailing_line{ std::move(line_buffer) };
                    line_buffer.clear();
                    trailing_line.push_back('\n');
                    if (!sse_handler(trailing_line)) throw std::runtime_error{ "Gradio SSE result handler stopped before completion" };
                }
                dispatch_event();
                if (!final_data) throw std::runtime_error{ "Gradio SSE stream ended without a complete event" };
                if (!handler({ final_data->dump(), false })) return;
                return;
            }
            const public_api::HttpRequestData config_request{ make_request("GET", path_prefix + "/config", {}, {}) };
            const public_api::HttpResponseData config_response{ http_executor(config_request) };
            public_api::EnsureSuccess(config_response);
            const nlohmann::json config = nlohmann::json::parse(config_response.body);
            if (!config.is_object() || !config.contains("dependencies") || !config.at("dependencies").is_array())
                throw std::invalid_argument{ "Gradio /config response must contain a dependencies array" };
            const auto& dependencies{ config.at("dependencies") };
            std::size_t function_index{};
            if (!cfg.stable_diffusion.api_gradio_api_name.empty())
            {
                bool found{};
                for (std::size_t dependency_index{}; dependency_index < dependencies.size(); ++dependency_index)
                {
                    const nlohmann::json& candidate{ dependencies.at(dependency_index) };
                    if (!candidate.is_object() || !candidate.contains("api_name") || !candidate.at("api_name").is_string()
                        || candidate.at("api_name").get<std::string>() != cfg.stable_diffusion.api_gradio_api_name)
                        continue;
                    if (found)
                        throw std::invalid_argument{ "stable-diffusion-api gradio API name matches multiple server dependencies" };
                    function_index = dependency_index;
                    found = true;
                }
                if (!found)
                    throw std::invalid_argument{ "stable-diffusion-api gradio API name is not present in the server dependencies" };
            }
            else
            {
                function_index = static_cast<std::size_t>(cfg.stable_diffusion.api_gradio_fn_index);
                if (function_index >= dependencies.size())
                    throw std::invalid_argument{ "stable-diffusion-api gradio function index is not present in the server dependencies" };
            }
            if (!dependencies.at(function_index).is_object())
                throw std::invalid_argument{ "stable-diffusion-api gradio function index is not present in the server dependencies" };
            const nlohmann::json& dependency{ dependencies.at(function_index) };
            if (!dependency.contains("inputs") || !dependency.at("inputs").is_array())
                throw std::invalid_argument{ "Gradio dependency inputs must be an array" };
            if (!dependency.contains("backend_fn") || !dependency.at("backend_fn").is_boolean()
                || !dependency.at("backend_fn").get<bool>())
            {
                throw std::invalid_argument{ "stable-diffusion-api gradio function index does not refer to a backend function" };
            }
            if (dependency.contains("api_name") && dependency.at("api_name").is_boolean()
                && !dependency.at("api_name").get<bool>())
            {
                throw std::invalid_argument{ "stable-diffusion-api gradio function index is not exposed as an API endpoint" };
            }
            if (dependency.contains("queue") && !dependency.at("queue").is_boolean() && !dependency.at("queue").is_null())
                throw std::invalid_argument{ "Gradio dependency queue field must be a boolean or null" };
            const bool dependency_uses_queue{ !dependency.contains("queue") || dependency.at("queue").is_null()
                || dependency.at("queue").get<bool>() };
            const bool use_websocket{ GradioSupportsQueuedWebsocket(config) && dependency_uses_queue };
            const auto get_serializer_kind{ [](std::string_view component_type, std::string_view component_serializer)
            {
                if (component_type == "file" || component_type == "uploadbutton") return std::string{ "upload" };
                if (component_serializer == "ImgSerializable" || (component_serializer.empty() && component_type == "image"))
                    return std::string{ "image" };
                if (component_serializer == "VideoSerializable" || (component_serializer.empty() && component_type == "video"))
                    return std::string{ "video" };
                if (component_serializer == "FileSerializable" || component_serializer == "File" || component_serializer == "UploadButton"
                    || (component_serializer.empty() && (component_type == "audio" || component_type == "model3d")))
                    return std::string{ "file" };
                if (component_serializer == "GallerySerializable" || (component_serializer.empty() && component_type == "gallery"))
                    return std::string{ "gallery" };
                if (component_serializer == "JSONSerializable"
                    || (component_serializer.empty() && (component_type == "dataframe" || component_type == "timeseries"
                        || component_type == "label" || component_type == "highlightedtext" || component_type == "json"
                        || component_type == "chatbot" || component_type == "plot" || component_type == "barplot"
                        || component_type == "lineplot" || component_type == "scatterplot" || component_type == "annotatedimage")))
                    return std::string{ "json" };
                return std::string{};
            } };
            const auto deserialize_outputs{ [&](nlohmann::json& output_data)
            {
                if (cfg.stable_diffusion.api_gradio_output_dir.empty()) return;
                if (!binary_storage) throw std::invalid_argument{ "stable-diffusion-api gradio output directory requires binary storage" };
                if (!dependency.contains("outputs") || !dependency.at("outputs").is_array()
                    || !config.contains("components") || !config.at("components").is_array())
                    throw std::invalid_argument{ "Gradio output deserialization requires dependency outputs and components" };
                const auto extension_for{ [](std::string_view hint, std::string_view mime_type)
                {
                    std::string extension{};
                    const std::size_t dot_position{ hint.find_last_of('.') };
                    if (dot_position != std::string_view::npos && dot_position + 1 < hint.size())
                    {
                        for (const unsigned char character : hint.substr(dot_position + 1))
                        {
                            if (extension.size() == 10 || !((character >= 'a' && character <= 'z')
                                || (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9'))) break;
                            extension.push_back(static_cast<char>(std::tolower(character)));
                        }
                    }
                    if (!extension.empty()) return extension;
                    const std::size_t mime_end{ mime_type.find_first_of(";,") };
                    const std::string_view mime{ mime_type.substr(0, mime_end) };
                    if (mime == "image/jpeg") return std::string{ "jpg" };
                    const std::size_t slash{ mime.find('/') };
                    if (slash != std::string_view::npos && slash + 1 < mime.size()) return std::string{ mime.substr(slash + 1) };
                    return std::string{ "bin" };
                } };
                const auto save_bytes{ [&](std::size_t output_index, std::string_view item_suffix, std::string_view extension,
                    std::string_view bytes, std::string_view output_base)
                {
                    const std::string relative_base{ output_base.empty()
                        ? cfg.stable_diffusion.api_gradio_output_dir + "/gradio-output-" + std::to_string(output_index) + std::string{ item_suffix }
                        : std::string{ output_base } };
                    const std::string relative_path{ relative_base + "." + std::string{ extension } };
                    binary_storage(relative_path, bytes);
                    return relative_path;
                } };
                const auto save_data_uri{ [&](std::size_t output_index, std::string_view item_suffix, const nlohmann::json& value,
                    std::string_view output_base) -> nlohmann::json
                {
                    if (value.is_null() || (value.is_string() && value.get_ref<const std::string&>().empty())) return nullptr;
                    if (!value.is_string()) throw std::invalid_argument{ "Gradio serialized output must be a data URI string" };
                    const std::string& data_uri{ value.get_ref<const std::string&>() };
                    const std::size_t comma_position{ data_uri.find(',') };
                    if (!data_uri.starts_with("data:") || comma_position == std::string::npos
                        || data_uri.substr(0, comma_position).find(";base64") == std::string::npos)
                        throw std::invalid_argument{ "Gradio output data URI must contain base64 data" };
                    const std::string mime_type{ data_uri.substr(5, data_uri.find(';') - 5) };
                    const std::string bytes{ string_utils::Base64Decode(std::string_view{ data_uri }.substr(comma_position + 1)) };
                    return save_bytes(output_index, item_suffix, extension_for({}, mime_type), bytes, output_base);
                } };
                const auto save_file_data{ [&](std::size_t output_index, std::string_view item_suffix, const nlohmann::json& value,
                    std::string_view output_base) -> nlohmann::json
                {
                    if (value.is_null() || (value.is_string() && value.get_ref<const std::string&>().empty())) return nullptr;
                    if (value.is_string())
                    {
                        const std::string& encoded_data{ value.get_ref<const std::string&>() };
                        if (encoded_data.starts_with("data:")) return save_data_uri(output_index, item_suffix, value, output_base);
                        const std::string bytes{ string_utils::Base64Decode(encoded_data) };
                        return save_bytes(output_index, item_suffix, "bin", bytes, output_base);
                    }
                    if (!value.is_object()) throw std::invalid_argument{ "Gradio FileData output must be an object" };
                    if (value.contains("is_stream"))
                    {
                        if (!value.at("is_stream").is_boolean())
                            throw std::invalid_argument{ "Gradio FileData is_stream field must be a boolean" };
                        if (value.at("is_stream").get<bool>())
                        {
                            if (!http_stream_executor || !value.contains("name") || !value.at("name").is_string())
                                throw std::invalid_argument{ "Gradio streamed FileData requires a name and HTTP stream executor" };
                            const std::string& stream_name{ value.at("name").get_ref<const std::string&>() };
                            const std::size_t first_separator{ stream_name.find('/') };
                            const std::size_t second_separator{ stream_name.find('/', first_separator == std::string::npos
                                ? stream_name.size() : first_separator + 1) };
                            const auto is_decimal{ [](std::string_view number)
                            {
                                return !number.empty() && std::all_of(number.begin(), number.end(), [](unsigned char character)
                                    { return character >= '0' && character <= '9'; });
                            } };
                            if (first_separator == std::string::npos || second_separator == std::string::npos
                                || stream_name.substr(0, first_separator) != session_hash
                                || stream_name.find('/', second_separator + 1) != std::string::npos
                                || !is_decimal(std::string_view{ stream_name }.substr(first_separator + 1,
                                    second_separator - first_separator - 1))
                                || !is_decimal(std::string_view{ stream_name }.substr(second_separator + 1)))
                            {
                                throw std::invalid_argument{ "Gradio streamed FileData name must be session_hash/run/component_id" };
                            }
                            std::string streamed_bytes{};
                            const public_api::HttpRequestData stream_request{ make_request("GET",
                                path_prefix + "/stream/" + stream_name, {}, {}) };
                            const public_api::HttpStreamResponseData stream_response{ http_stream_executor(stream_request,
                                [&](std::string_view chunk)
                                {
                                    streamed_bytes.append(chunk);
                                    return true;
                                }) };
                            public_api::EnsureSuccess({ stream_response.status_code, {}, stream_response.content_type, false });
                            const std::string hint{ value.contains("orig_name") && value.at("orig_name").is_string()
                                ? value.at("orig_name").get<std::string>() : std::string{} };
                            return save_bytes(output_index, item_suffix, extension_for(hint, {}), streamed_bytes, output_base);
                        }
                    }
                    if (!value.contains("is_file") || !value.at("is_file").is_boolean())
                        throw std::invalid_argument{ "Gradio FileData output must contain a boolean is_file" };
                    if (value.at("is_file").get<bool>())
                    {
                        if (!value.contains("name") || !value.at("name").is_string())
                            throw std::invalid_argument{ "Gradio FileData output must contain a server path name" };
                        const std::string& server_path{ value.at("name").get_ref<const std::string&>() };
                        const std::string target{ path_prefix + "/file=" + EncodeGradioFilePath(server_path) };
                        const public_api::HttpRequestData file_request{ make_request("GET", target, {}, {}) };
                        const public_api::HttpResponseData file_response{ http_executor(file_request) };
                        public_api::EnsureSuccess(file_response);
                        const std::string hint{ value.contains("orig_name") && value.at("orig_name").is_string()
                            ? value.at("orig_name").get<std::string>() : server_path };
                        return save_bytes(output_index, item_suffix, extension_for(hint, {}), file_response.body, output_base);
                    }
                    if (!value.contains("data") || !value.at("data").is_string())
                        throw std::invalid_argument{ "inline Gradio FileData output must contain a data URI" };
                    return save_data_uri(output_index, item_suffix, value.at("data"), output_base);
                } };
                for (std::size_t output_index{}; output_index < output_data.size()
                    && output_index < dependency.at("outputs").size(); ++output_index)
                {
                    const nlohmann::json& component_id{ dependency.at("outputs").at(output_index) };
                    const auto component_iterator{ std::find_if(config.at("components").begin(), config.at("components").end(),
                        [&](const nlohmann::json& component)
                        {
                            return component.is_object() && component.contains("id") && component.at("id") == component_id;
                        }) };
                    if (component_iterator == config.at("components").end() || !component_iterator->contains("type")
                        || !component_iterator->at("type").is_string()) continue;
                    std::string component_serializer{};
                    if (component_iterator->contains("serializer") && component_iterator->at("serializer").is_string())
                        component_serializer = component_iterator->at("serializer").get<std::string>();
                    const std::string serializer_kind{ get_serializer_kind(component_iterator->at("type").get<std::string>(), component_serializer) };
                    nlohmann::json& value{ output_data.at(output_index) };
                    if (serializer_kind == "image") value = save_data_uri(output_index, {}, value, {});
                    else if (serializer_kind == "file" || serializer_kind == "upload")
                    {
                        if (value.is_array())
                        {
                            for (std::size_t item_index{}; item_index < value.size(); ++item_index)
                                value.at(item_index) = save_file_data(output_index, "-" + std::to_string(item_index), value.at(item_index), {});
                        }
                        else value = save_file_data(output_index, {}, value, {});
                    }
                    else if (serializer_kind == "video")
                    {
                        if (!value.is_array() || value.empty()) throw std::invalid_argument{ "Gradio VideoSerializable output must be a non-empty array" };
                        value = save_file_data(output_index, {}, value.at(0), {});
                    }
                    else if (serializer_kind == "json")
                        value = save_bytes(output_index, {}, "json", value.dump(2), {});
                    else if (serializer_kind == "gallery")
                    {
                        if (value.is_null()) continue;
                        if (!value.is_array()) throw std::invalid_argument{ "Gradio GallerySerializable output must be an array" };
                        const std::string gallery_path{ cfg.stable_diffusion.api_gradio_output_dir + "/gradio-output-" + std::to_string(output_index) };
                        nlohmann::json captions = nlohmann::json::object();
                        for (std::size_t image_index{}; image_index < value.size(); ++image_index)
                        {
                            const nlohmann::json& item{ value.at(image_index) };
                            const nlohmann::json* image_value{ &item };
                            nlohmann::json caption{};
                            if (item.is_array())
                            {
                                if (item.size() != 2) throw std::invalid_argument{ "Gradio gallery item must contain an image and caption" };
                                image_value = &item.at(0);
                                caption = item.at(1);
                            }
                            const std::string image_base{ gallery_path + "/image-" + std::to_string(image_index) };
                            const nlohmann::json saved_image = save_file_data(output_index, {}, *image_value, image_base);
                            if (saved_image.is_string()) captions[saved_image.get<std::string>()] = std::move(caption);
                        }
                        binary_storage(gallery_path + "/captions.json", captions.dump(2));
                        value = gallery_path;
                    }
                }
            } };
            struct GradioFileInput
            {
                std::size_t input_index{};
                std::vector<std::string> paths;
                std::string serializer;
            };
            std::vector<GradioFileInput> file_inputs;
            if (!cfg.stable_diffusion.api_gradio_files.empty())
            {
                if (!file_reader) throw std::invalid_argument{ "stable-diffusion-api gradio file input requires a file reader" };
                const nlohmann::json files = nlohmann::json::parse(cfg.stable_diffusion.api_gradio_files);
                if (!files.is_object()) throw std::invalid_argument{ "stable-diffusion-api gradio files must be a JSON object" };
                if (!config.contains("components") || !config.at("components").is_array())
                    throw std::invalid_argument{ "Gradio /config response must contain components to validate file inputs" };
                for (const auto& [input_index_text, file_values] : files.items())
                {
                    std::size_t input_index{};
                    const auto index_result{ std::from_chars(input_index_text.data(), input_index_text.data() + input_index_text.size(), input_index) };
                    if (input_index_text.empty() || index_result.ec != std::errc{}
                        || index_result.ptr != input_index_text.data() + input_index_text.size()
                        || input_index >= inputs.size() || input_index >= dependency.at("inputs").size())
                    {
                        throw std::invalid_argument{ "stable-diffusion-api gradio file input index is invalid or out of range" };
                    }
                    const nlohmann::json& component_id{ dependency.at("inputs").at(input_index) };
                    const auto component_iterator{ std::find_if(config.at("components").begin(), config.at("components").end(),
                        [&](const nlohmann::json& component)
                        {
                            return component.is_object() && component.contains("id") && component.at("id") == component_id;
                        }) };
                    if (component_iterator == config.at("components").end() || !component_iterator->contains("type")
                        || !component_iterator->at("type").is_string())
                    {
                        throw std::invalid_argument{ "stable-diffusion-api gradio file input index must identify a configured component" };
                    }
                    const std::string component_type{ component_iterator->at("type").get<std::string>() };
                    std::string component_serializer{};
                    if (component_iterator->contains("serializer"))
                    {
                        if (!component_iterator->at("serializer").is_string())
                            throw std::invalid_argument{ "Gradio component serializer must be a string" };
                        component_serializer = component_iterator->at("serializer").get<std::string>();
                    }
                    std::string serializer_kind{ get_serializer_kind(component_type, component_serializer) };
                    if (serializer_kind.empty())
                        throw std::invalid_argument{ "stable-diffusion-api gradio file input component uses an unsupported Gradio serializer" };
                    GradioFileInput file_input;
                    file_input.input_index = input_index;
                    file_input.serializer = std::move(serializer_kind);
                    if (file_values.is_string()) file_input.paths.push_back(file_values.get<std::string>());
                    else if (file_values.is_array())
                    {
                        for (const auto& path : file_values)
                        {
                            if (!path.is_string()) throw std::invalid_argument{ "stable-diffusion-api gradio file paths must be strings" };
                            file_input.paths.push_back(path.get<std::string>());
                        }
                    }
                    else throw std::invalid_argument{ "stable-diffusion-api gradio file inputs must be paths or arrays of paths" };
                    if (file_input.paths.empty() || std::any_of(file_input.paths.begin(), file_input.paths.end(),
                        [](const std::string& path) { return path.empty(); }))
                    {
                        throw std::invalid_argument{ "stable-diffusion-api gradio file input paths must not be empty" };
                    }
                    if ((file_input.serializer == "image" || file_input.serializer == "video" || file_input.serializer == "json"
                        || file_input.serializer == "gallery")
                        && file_input.paths.size() != 1)
                    {
                        throw std::invalid_argument{ "this Gradio component serializer accepts exactly one input file" };
                    }
                    file_inputs.push_back(std::move(file_input));
                }
            }
            if (!file_inputs.empty())
            {
                constexpr std::string_view kBoundaryPrefix{ "----HermitGradio" };
                const std::string boundary{ std::string{ kBoundaryPrefix } + session_hash };
                std::string multipart_body{};
                std::vector<std::string> upload_original_names{};
                std::vector<const GradioFileInput*> upload_inputs{};
                const auto to_utf8{ [](const std::u8string& value)
                {
                    return std::string{ reinterpret_cast<const char*>(value.data()), value.size() };
                } };
                const auto mime_type_for{ [](const std::filesystem::path& path)
                {
                    std::string extension{ path.extension().string() };
                    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character)
                    {
                        return static_cast<char>(std::tolower(character));
                    });
                    if (extension == ".png") return std::string{ "image/png" };
                    if (extension == ".jpg" || extension == ".jpeg") return std::string{ "image/jpeg" };
                    if (extension == ".gif") return std::string{ "image/gif" };
                    if (extension == ".webp") return std::string{ "image/webp" };
                    if (extension == ".bmp") return std::string{ "image/bmp" };
                    if (extension == ".tif" || extension == ".tiff") return std::string{ "image/tiff" };
                    if (extension == ".wav") return std::string{ "audio/wav" };
                    if (extension == ".mp3") return std::string{ "audio/mpeg" };
                    if (extension == ".m4a") return std::string{ "audio/mp4" };
                    if (extension == ".ogg") return std::string{ "audio/ogg" };
                    if (extension == ".opus") return std::string{ "audio/opus" };
                    if (extension == ".flac") return std::string{ "audio/flac" };
                    if (extension == ".mp4") return std::string{ "video/mp4" };
                    if (extension == ".webm") return std::string{ "video/webm" };
                    if (extension == ".mov") return std::string{ "video/quicktime" };
                    if (extension == ".json") return std::string{ "application/json" };
                    return std::string{};
                } };
                for (const GradioFileInput& file_input : file_inputs)
                {
                    if (file_input.serializer != "upload") continue;
                    upload_inputs.push_back(&file_input);
                    for (const std::string& file_name : file_input.paths)
                    {
                        const std::filesystem::path path{ filesystem::StringToPathByConfig(file_name, cfg) };
                        const std::string original_name{ to_utf8(path.filename().u8string()) };
                        if (original_name.empty() || std::any_of(original_name.begin(), original_name.end(), [](unsigned char character)
                            { return character < 0x20 || character == 0x7f; }))
                        {
                            throw std::invalid_argument{ "Gradio upload filename is empty or contains control characters" };
                        }
                        std::string escaped_filename{};
                        for (const char character : original_name)
                        {
                            if (character == '"' || character == '\\') escaped_filename.push_back('\\');
                            escaped_filename.push_back(character);
                        }
                        multipart_body += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"files\"; filename=\""
                            + escaped_filename + "\"\r\nContent-Type: application/octet-stream\r\n\r\n";
                        multipart_body += file_reader(path, std::ios::binary);
                        multipart_body += "\r\n";
                        upload_original_names.push_back(original_name);
                    }
                }
                if (!upload_inputs.empty())
                {
                    multipart_body += "--" + boundary + "--\r\n";
                    const public_api::HttpRequestData upload_request{ make_request("POST", path_prefix + "/upload",
                        std::move(multipart_body), "multipart/form-data; boundary=" + boundary) };
                    const public_api::HttpResponseData upload_response{ http_executor(upload_request) };
                    public_api::EnsureSuccess(upload_response);
                    const nlohmann::json uploaded_paths = nlohmann::json::parse(upload_response.body);
                    if (!uploaded_paths.is_array() || uploaded_paths.size() != upload_original_names.size()
                        || std::any_of(uploaded_paths.begin(), uploaded_paths.end(), [](const nlohmann::json& value) { return !value.is_string(); }))
                    {
                        throw std::invalid_argument{ "Gradio /upload response must contain one path per uploaded file" };
                    }
                    std::size_t uploaded_index{};
                    for (const GradioFileInput* file_input : upload_inputs)
                    {
                        nlohmann::json metadata = nlohmann::json::array();
                        for (std::size_t file_index{}; file_index < file_input->paths.size(); ++file_index, ++uploaded_index)
                        {
                            metadata.push_back({ { "is_file", true }, { "name", uploaded_paths.at(uploaded_index) },
                                { "orig_name", upload_original_names.at(uploaded_index) }, { "data", nullptr } });
                        }
                        inputs[file_input->input_index] = file_input->paths.size() == 1 ? metadata.at(0) : metadata;
                    }
                }
                for (const GradioFileInput& file_input : file_inputs)
                {
                    if (file_input.serializer == "upload") continue;
                    if (file_input.serializer == "gallery")
                    {
                        const std::filesystem::path gallery_path{ filesystem::StringToPathByConfig(file_input.paths.at(0), cfg) };
                        const std::filesystem::path captions_path{ gallery_path / "captions.json" };
                        const nlohmann::ordered_json captions = nlohmann::ordered_json::parse(file_reader(captions_path, std::ios::binary));
                        if (!captions.is_object()) throw std::invalid_argument{ "Gradio GallerySerializable captions.json must contain an object" };
                        nlohmann::json gallery_items = nlohmann::json::array();
                        for (const auto& [image_path_text, caption] : captions.items())
                        {
                            if (image_path_text.empty()) throw std::invalid_argument{ "Gradio gallery image path must not be empty" };
                            const std::filesystem::path image_path{ filesystem::StringToPathByConfig(image_path_text, cfg) };
                            const std::string image_bytes{ file_reader(image_path, std::ios::binary) };
                            const std::string image_mime_type{ mime_type_for(image_path) };
                            const std::string image_data_uri{ "data:" + image_mime_type + ";base64," + string_utils::Base64Encode(image_bytes) };
                            const std::string image_name{ to_utf8(image_path.u8string()) };
                            const std::string original_name{ to_utf8(image_path.filename().u8string()) };
                            gallery_items.push_back(nlohmann::json::array({
                                nlohmann::json{ { "name", image_name }, { "data", image_data_uri },
                                    { "orig_name", original_name }, { "is_file", false }, { "size", image_bytes.size() } },
                                caption
                            }));
                        }
                        inputs[file_input.input_index] = std::move(gallery_items);
                        continue;
                    }
                    nlohmann::json serialized_files = nlohmann::json::array();
                    for (const std::string& file_name : file_input.paths)
                    {
                        const std::filesystem::path path{ filesystem::StringToPathByConfig(file_name, cfg) };
                        const std::string original_name{ to_utf8(path.filename().u8string()) };
                        if (original_name.empty() || std::any_of(original_name.begin(), original_name.end(), [](unsigned char character)
                            { return character < 0x20 || character == 0x7f; }))
                        {
                            throw std::invalid_argument{ "Gradio input filename is empty or contains control characters" };
                        }
                        const std::string contents{ file_reader(path, std::ios::binary) };
                        const std::string mime_type{ mime_type_for(path) };
                        const std::string data_uri{ "data:" + mime_type + ";base64," + string_utils::Base64Encode(contents) };
                        if (file_input.serializer == "image")
                        {
                            inputs[file_input.input_index] = data_uri;
                            continue;
                        }
                        if (file_input.serializer == "json")
                        {
                            inputs[file_input.input_index] = nlohmann::json::parse(contents);
                            continue;
                        }
                        const std::u8string utf8_path{ path.u8string() };
                        nlohmann::json file_metadata{
                            { "name", to_utf8(utf8_path) }, { "data", data_uri }, { "orig_name", original_name },
                            { "is_file", false }, { "size", contents.size() }
                        };
                        serialized_files.push_back(std::move(file_metadata));
                    }
                    if (file_input.serializer == "image" || file_input.serializer == "json") continue;
                    if (file_input.serializer == "video")
                        inputs[file_input.input_index] = nlohmann::json::array({ serialized_files.at(0), nullptr });
                    else
                        inputs[file_input.input_index] = file_input.paths.size() == 1 ? serialized_files.at(0) : serialized_files;
                }
            }
            const nlohmann::json payload{ { "data", inputs }, { "fn_index", function_index }, { "session_hash", session_hash } };

            if (!use_websocket)
            {
                const public_api::HttpRequestData request{ make_request("POST", path_prefix + "/api/predict/", payload.dump(), "application/json") };
                const public_api::HttpResponseData response{ http_executor(request) };
                public_api::EnsureSuccess(response);
                nlohmann::json result = nlohmann::json::parse(response.body);
                if (!result.is_object() || !result.contains("data") || !result.at("data").is_array())
                    throw std::invalid_argument{ "Gradio /api/predict response must contain a data array" };
                if (!cfg.stable_diffusion.api_gradio_output_dir.empty())
                {
                    deserialize_outputs(result.at("data"));
                    if (!handler({ result.dump(), false })) return;
                }
                else if (!handler({ response.body, false })) return;
                return;
            }

            nlohmann::json hash_payload{ { "fn_index", function_index }, { "session_hash", session_hash } };
            const std::string request_message{ payload.dump() };
            const std::string hash_message{ hash_payload.dump() };
            std::optional<std::string> pending_message;
            bool completed{};
            const public_api::HttpRequestData request{ make_request("GET", path_prefix + "/queue/join", {}, {}) };
            const public_api::WebsocketMessageSource source{ [&](std::string& outgoing_message)
            {
                if (completed) return public_api::WebsocketMessageSourceResult::kDone;
                if (!pending_message) return public_api::WebsocketMessageSourceResult::kWait;
                outgoing_message = std::move(*pending_message);
                pending_message.reset();
                return public_api::WebsocketMessageSourceResult::kMessage;
            } };
            const public_api::WebsocketMessageHandler message_handler{ [&](const public_api::WebsocketMessage& message)
            {
                if (message.binary) return handler(message);
                nlohmann::json event = nlohmann::json::parse(message.data);
                if (!event.is_object() || !event.contains("msg") || !event.at("msg").is_string())
                    throw std::invalid_argument{ "Gradio WebSocket event must contain a string msg" };
                const std::string& message_type{ event.at("msg").get_ref<const std::string&>() };
                if (message_type == "send_hash") pending_message = hash_message;
                else if (message_type == "send_data") pending_message = request_message;
                else if (message_type == "queue_full") throw std::runtime_error{ "Gradio queue is full" };
                else if (message_type == "unexpected_error" || message_type == "Server stopped unexpectedly.")
                    throw std::runtime_error{ event.value("error", message_type) };
                else if (message_type == "process_completed")
                {
                    if (!event.contains("output") || !event.at("output").is_object()
                        || !event.at("output").contains("data") || !event.at("output").at("data").is_array())
                    {
                        throw std::invalid_argument{ "Gradio process_completed event must contain output.data array" };
                    }
                    if (event.contains("success") && event.at("success").is_boolean() && !event.at("success").get<bool>())
                        throw std::runtime_error{ event.value("error", "Gradio prediction failed") };
                    if (!cfg.stable_diffusion.api_gradio_output_dir.empty()) deserialize_outputs(event.at("output").at("data"));
                    completed = true;
                }
                if (completed && !cfg.stable_diffusion.api_gradio_output_dir.empty())
                {
                    if (!handler({ event.dump(), false })) return false;
                }
                else if (!handler(message)) return false;
                return !completed;
            } };
            websocket_executor(request, source, message_handler);
            if (!completed) throw std::runtime_error{ "Gradio WebSocket closed before process_completed" };
        }
    } // namespace sd

} // namespace Hermit
