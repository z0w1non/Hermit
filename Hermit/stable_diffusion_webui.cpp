#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <ios>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <boost/url.hpp>
#include <nlohmann/json.hpp>

#include "config.hpp"
#include "sd_api.hpp"
#include "sd_runtime_api.hpp"
#include "filesystem.hpp"
#include "log.hpp"
#include "errors.hpp"
#include "json_object_keys_internal.hpp"
#include "string_utils.hpp"
#include "public_http_api.hpp"
#include "public_http_adapter.hpp"
#include "sd_api_request_internal.hpp"

namespace hermit
{
    namespace sd
    {
        std::string internal::DecodeGeneratedImage(std::string_view response)
        {
            nlohmann::json document;
            try { document = hermit::internal::ParseJsonWithUniqueKeys(response); }
            catch (const nlohmann::json::exception&) { hermit::ThrowBackendResponse("Invalid Stable Diffusion response JSON"); }
            catch (const std::invalid_argument&) { hermit::ThrowBackendResponse("Invalid Stable Diffusion response JSON"); }
            if (!document.is_object() || !document.contains("images") || !document.at("images").is_array()
                || document.at("images").empty() || !document.at("images").front().is_string())
                hermit::ThrowBackendResponse("Stable Diffusion response requires an image");
            const auto& encoded{ document.at("images").front().get_ref<const std::string&>() };
            if (encoded.empty() || !string_utils::IsBase64(encoded, 0))
                hermit::ThrowBackendResponse("Stable Diffusion response image must be nonempty base64");
            return string_utils::Base64Decode(encoded);
        }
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

        static void ValidateTxt2ImgRequestDimensions(const Config& cfg)
        {
            const auto& parameters{ cfg.stable_diffusion.txt2img };
            if (parameters.hr_resize_x < 0 || parameters.hr_resize_y < 0)
            {
                throw std::invalid_argument{
                    "--stable-diffusion-webui-high-resolution-resize-width and --stable-diffusion-webui-high-resolution-resize-height must be zero or positive" };
            }
        }

        nlohmann::json MakeTxt2ImgRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt)
        {
            ValidateTxt2ImgRequestDimensions(cfg);
            nlohmann::json json(cfg.stable_diffusion.txt2img);
            if (cfg.stable_diffusion.txt2img.hr_upscaler.empty()) json.erase("hr_upscaler");
            return json;
        }

        static nlohmann::json MakeTxt2ImgRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt, const filesystem::FileReader& reader)
        {
            ValidateTxt2ImgRequestDimensions(cfg);
            nlohmann::json json(cfg.stable_diffusion.txt2img);
            if (cfg.stable_diffusion.txt2img.hr_upscaler.empty()) json.erase("hr_upscaler");
            return json;
        }

        static void ValidateImg2ImgInitialImages(const Config& cfg)
        {
            if (cfg.stable_diffusion.img2img.init_images.empty())
            {
                throw std::invalid_argument{ "img2img requires at least one --stable-diffusion-webui-initial-images file" };
            }
        }

        nlohmann::json MakeImg2ImgRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt)
        {
            ValidateImg2ImgInitialImages(cfg);
            nlohmann::json json(cfg.stable_diffusion.img2img);
            json.erase("target");
            if (cfg.stable_diffusion.img2img.seed_resize_from_h == -1)
            {
                json["seed_resize_from_h"] = cfg.stable_diffusion.common.seed_resize_from_h;
            }
            if (cfg.stable_diffusion.img2img.seed_resize_from_w == -1)
            {
                json["seed_resize_from_w"] = cfg.stable_diffusion.common.seed_resize_from_w;
            }
            if (!cfg.stable_diffusion.img2img.image_cfg_scale)
            {
                json.erase("image_cfg_scale");
            }
            if (!cfg.stable_diffusion.img2img.mask_blur_x) json.erase("mask_blur_x");
            if (!cfg.stable_diffusion.img2img.mask_blur_y) json.erase("mask_blur_y");
            if (!cfg.stable_diffusion.img2img.mask_blur) json.erase("mask_blur");
            if (!cfg.stable_diffusion.img2img.initial_noise_multiplier) json.erase("initial_noise_multiplier");
            json["init_images"] = filesystem::ImagePathsToBase64EncodedStrings(cfg.stable_diffusion.img2img.init_images, cfg);
            if (cfg.stable_diffusion.img2img.mask.empty())
            {
                json.erase("mask");
            }
            else
            {
                json["mask"] = filesystem::ImagePathToBase64EncodedString(cfg.stable_diffusion.img2img.mask, cfg);
            }
            return json;
        }

        static nlohmann::json MakeImg2ImgRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt, const filesystem::FileReader& reader)
        {
            ValidateImg2ImgInitialImages(cfg);
            nlohmann::json json(cfg.stable_diffusion.img2img);
            json.erase("target");
            if (cfg.stable_diffusion.img2img.seed_resize_from_h == -1)
            {
                json["seed_resize_from_h"] = cfg.stable_diffusion.common.seed_resize_from_h;
            }
            if (cfg.stable_diffusion.img2img.seed_resize_from_w == -1)
            {
                json["seed_resize_from_w"] = cfg.stable_diffusion.common.seed_resize_from_w;
            }
            if (!cfg.stable_diffusion.img2img.image_cfg_scale)
            {
                json.erase("image_cfg_scale");
            }
            if (!cfg.stable_diffusion.img2img.mask_blur_x) json.erase("mask_blur_x");
            if (!cfg.stable_diffusion.img2img.mask_blur_y) json.erase("mask_blur_y");
            if (!cfg.stable_diffusion.img2img.mask_blur) json.erase("mask_blur");
            if (!cfg.stable_diffusion.img2img.initial_noise_multiplier) json.erase("initial_noise_multiplier");
            nlohmann::json images = nlohmann::json::array();
            for (const auto& path : cfg.stable_diffusion.img2img.init_images)
            {
                images.push_back(ImageInfo::FromFile(path, cfg, reader).base64_image);
            }
            json["init_images"] = std::move(images);
            if (cfg.stable_diffusion.img2img.mask.empty())
            {
                json.erase("mask");
            }
            else
            {
                json["mask"] = ImageInfo::FromFile(cfg.stable_diffusion.img2img.mask, cfg, reader).base64_image;
            }
            return json;
        }

        static void ApplyGenerationOptions(const Config& cfg, nlohmann::json& request)
        {
            if (cfg.stable_diffusion.generation_options.empty()) return;
            const nlohmann::json options = hermit::internal::ParseJsonWithUniqueKeys(cfg.stable_diffusion.generation_options);
            if (!options.is_object())
            {
                throw std::invalid_argument{ "--stable-diffusion-webui-generation-options requires a JSON object" };
            }
            request.update(options);
        }

        static void ValidateReturnedImages(const nlohmann::json& request)
        {
            if (request.contains("send_images") && (!request.at("send_images").is_boolean() || !request.at("send_images").get<bool>()))
            {
                throw std::invalid_argument{ "Stable Diffusion WebUI generate requires send_images=true to retrieve and save the generated image" };
            }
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

        static void ApplyRefinerOptions(const Config& cfg, nlohmann::json& request)
        {
            if (cfg.stable_diffusion.common.refiner_checkpoint.empty()) return;

            nlohmann::json& alwayson_scripts = request["alwayson_scripts"];
            if (alwayson_scripts.is_null())
            {
                alwayson_scripts = nlohmann::json::object();
            }
            if (!alwayson_scripts.is_object())
            {
                throw std::invalid_argument{ "alwayson_scripts must be a JSON object when --stable-diffusion-webui-refiner-checkpoint is set" };
            }

            alwayson_scripts["Refiner"]["args"] =
            {
                true,
                cfg.stable_diffusion.common.refiner_checkpoint,
                cfg.stable_diffusion.common.refiner_switch_at
            };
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

            if (cfg.stable_diffusion.common.seed == -1) json.erase("seed");
            if (cfg.stable_diffusion.common.scheduler.empty()) json.erase("scheduler");
            if (!cfg.stable_diffusion.common.eta_explicit) json.erase("eta");
            if (!cfg.stable_diffusion.common.restore_faces_explicit) json.erase("restore_faces");
            if (!cfg.stable_diffusion.common.tiling_explicit) json.erase("tiling");
            if (!cfg.stable_diffusion.common.s_min_uncond_explicit) json.erase("s_min_uncond");
            if (!cfg.stable_diffusion.common.s_churn_explicit) json.erase("s_churn");
            if (!cfg.stable_diffusion.common.s_tmax_explicit) json.erase("s_tmax");
            if (!cfg.stable_diffusion.common.s_tmin_explicit) json.erase("s_tmin");
            if (!cfg.stable_diffusion.common.s_noise_explicit) json.erase("s_noise");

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
            ApplyRefinerOptions(cfg, json);

            ApplyGenerationOptions(cfg, json);
            ValidateReturnedImages(json);

            return json;
        }

        nlohmann::json MakeRequest(const Config& cfg, std::string_view prompt, std::string_view negative_prompt, const filesystem::FileReader& reader)
        {
            nlohmann::json json(cfg.stable_diffusion.common);
            json["prompt"] = prompt;
            json["negative_prompt"] = negative_prompt;
            if (cfg.stable_diffusion.common.seed == -1) json.erase("seed");
            if (cfg.stable_diffusion.common.scheduler.empty()) json.erase("scheduler");
            if (!cfg.stable_diffusion.common.eta_explicit) json.erase("eta");
            if (!cfg.stable_diffusion.common.restore_faces_explicit) json.erase("restore_faces");
            if (!cfg.stable_diffusion.common.tiling_explicit) json.erase("tiling");
            if (!cfg.stable_diffusion.common.s_min_uncond_explicit) json.erase("s_min_uncond");
            if (!cfg.stable_diffusion.common.s_churn_explicit) json.erase("s_churn");
            if (!cfg.stable_diffusion.common.s_tmax_explicit) json.erase("s_tmax");
            if (!cfg.stable_diffusion.common.s_tmin_explicit) json.erase("s_tmin");
            if (!cfg.stable_diffusion.common.s_noise_explicit) json.erase("s_noise");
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
            ApplyRefinerOptions(cfg, json);
            ApplyGenerationOptions(cfg, json);
            ValidateReturnedImages(json);
            return json;
        }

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
            public_api::AddHttpHeaders(cfg.http_headers, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            return internal::DecodeGeneratedImage(response.body);
        }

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
                    const nlohmann::json options = hermit::internal::ParseJsonWithUniqueKeys(cfg.stable_diffusion.api_options);
                    if (!options.is_object() || options.size() > 1 || (!options.empty() && (!options.contains("skip_current_image")
                        || !options.at("skip_current_image").is_boolean())))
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
                target = internal::NormalizeGradioPathPrefix(cfg.stable_diffusion.api_gradio_path_prefix) + "/info";
                method = HttpMethod::kGet;
                if (!cfg.stable_diffusion.api_options.empty())
                {
                    const nlohmann::json gradio_options = hermit::internal::ParseJsonWithUniqueKeys(cfg.stable_diffusion.api_options);
                    if (!gradio_options.is_object() || gradio_options.size() > 1 || (!gradio_options.empty() && (!gradio_options.contains("serialize")
                        || !gradio_options.at("serialize").is_boolean())))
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
                target = internal::NormalizeGradioPathPrefix(cfg.stable_diffusion.api_gradio_path_prefix) + "/queue/status";
                method = HttpMethod::kGet;
                if (!cfg.stable_diffusion.api_options.empty())
                    throw std::invalid_argument{ "stable-diffusion-api gradio-queue-status does not accept --stable-diffusion-api-options" };
            }
            else if (action == "gradio-startup-events")
            {
                target = internal::NormalizeGradioPathPrefix(cfg.stable_diffusion.api_gradio_path_prefix) + "/startup-events";
                method = HttpMethod::kGet;
                if (!cfg.stable_diffusion.api_options.empty())
                    throw std::invalid_argument{ "stable-diffusion-api gradio-startup-events does not accept --stable-diffusion-api-options" };
            }
            else if (action == "gradio-reset")
            {
                target = internal::NormalizeGradioPathPrefix(cfg.stable_diffusion.api_gradio_path_prefix) + "/reset";
                method = HttpMethod::kPost;
                const nlohmann::json reset_options = hermit::internal::ParseJsonWithUniqueKeys(cfg.stable_diffusion.api_options);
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
                const nlohmann::json options = hermit::internal::ParseJsonWithUniqueKeys(cfg.stable_diffusion.api_options);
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
                const nlohmann::json request_options = hermit::internal::ParseJsonWithUniqueKeys(cfg.stable_diffusion.api_options);
                if (!request_options.is_object() || request_options.empty())
                {
                    throw std::invalid_argument{ "stable-diffusion-api options-set requires a non-empty JSON object in --stable-diffusion-api-options" };
                }
                body = request_options.dump();
            }
            else if (action == "create-embedding" || action == "create-hypernetwork"
                || action == "train-embedding" || action == "train-hypernetwork")
            {
                const nlohmann::json request_options = hermit::internal::ParseJsonWithUniqueKeys(cfg.stable_diffusion.api_options);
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
                if (action == "stable-diffusion-webui-models") target = "/sdapi/v1/sd-models";
                if (action == "stable-diffusion-webui-vae") target = "/sdapi/v1/sd-vae";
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
                const nlohmann::json options = hermit::internal::ParseJsonWithUniqueKeys(cfg.stable_diffusion.api_options);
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
                const nlohmann::json request_options = hermit::internal::ParseJsonWithUniqueKeys(cfg.stable_diffusion.api_options);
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
            public_api::AddHttpHeaders(cfg.http_headers, request);
            const public_api::HttpResponseData response{ executor(request) };
            public_api::EnsureSuccess(response);
            if (action == "gradio-info")
            {
                const nlohmann::json info = hermit::internal::ParseJsonWithUniqueKeys(response.body);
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
                const nlohmann::json status = hermit::internal::ParseJsonWithUniqueKeys(response.body);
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
                const nlohmann::json startup_events = hermit::internal::ParseJsonWithUniqueKeys(response.body);
                if (!startup_events.is_boolean())
                    throw std::invalid_argument{ "Gradio /startup-events response must be a boolean" };
                return startup_events.dump();
            }
            if (action == "gradio-reset")
            {
                const nlohmann::json reset_result = hermit::internal::ParseJsonWithUniqueKeys(response.body);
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

        public_api::HttpResponseData MakeApiRequest(const Config& cfg, const public_api::HttpExecutor& executor,
            const filesystem::FileReader& reader)
        {
            const public_api::HttpRequestData request{ internal::BuildApiRequestData(cfg, reader) };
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
            return StreamApiRequest(cfg, executor, handler, reader);
        }

        public_api::HttpStreamResponseData StreamApiRequest(const Config& cfg,
            const public_api::HttpStreamExecutor& executor, const public_api::HttpStreamHandler& handler,
            const filesystem::FileReader& reader)
        {
            if (!executor || !handler) throw std::invalid_argument{ "stable-diffusion-api stream executor and handler are required" };
            const public_api::HttpRequestData request{ internal::BuildApiRequestData(cfg, reader) };
            const public_api::HttpStreamResponseData response{ executor(request, handler) };
            public_api::EnsureSuccess({ response.status_code, {}, response.content_type, false, response.headers });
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
                const nlohmann::json event = hermit::internal::ParseJsonWithUniqueKeys(message);
                if (!event.is_object()) throw std::invalid_argument{ "stable-diffusion-api WebSocket messages must be JSON objects" };
            }
            const public_api::HttpRequestData request{ internal::BuildApiRequestData(cfg, reader) };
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

    } // namespace sd

} // namespace Hermit
