#include <cmath>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <boost/program_options.hpp>
#include "nlohmann/json.hpp"

#include "command_line_generation_backend_options_internal.hpp"
#include "config.hpp"
#include "json_object_keys_internal.hpp"
#include "string_utils.hpp"

namespace hermit
{
    namespace command_line
    {
        namespace detail
        {
            void AddGenerationBackendOptions(Config& cfg, std::string_view command, std::string_view action,
                std::string_view backend, bool all_options, boost::program_options::options_description& target)
            {
                namespace po = boost::program_options;
                const auto make_to_json_notifier = [](auto& ref)
                {
                    return [&ref](const std::string& value)
                    {
                        try { ref = hermit::internal::ParseJsonWithUniqueKeys(value); }
                        catch (const nlohmann::json::exception&) { throw po::validation_error(po::validation_error::invalid_option_value); }
                        catch (const std::invalid_argument&) { throw po::validation_error(po::validation_error::invalid_option_value); }
                    };
                };
                const auto make_to_json_object_notifier = [](auto& ref)
                {
                    return [&ref](const std::string& value)
                    {
                        nlohmann::json parsed;
                        try { parsed = hermit::internal::ParseJsonWithUniqueKeys(value); }
                        catch (const nlohmann::json::exception&) { throw po::validation_error(po::validation_error::invalid_option_value); }
                        catch (const std::invalid_argument&) { throw po::validation_error(po::validation_error::invalid_option_value); }
                        if (!parsed.is_object())
                        {
                            throw po::invalid_option_value(value);
                        }
                        ref = parsed;
                    };
                };
                const auto make_unescape_string_notifier = [](auto& ref)
                {
                    return [&ref](const auto& value) { ref = string_utils::UnescapeString(value); };
                };
                po::options_description stable_diffusion_generation_options("Stable Diffusion generation");
                stable_diffusion_generation_options.add_options()
                    ("stable-diffusion-webui-generation-options", po::value(&cfg.stable_diffusion.generation_options)->default_value(""), "JSON object merged last into the request; may override generated fields")
                    ("stable-diffusion-webui-prompt-file", po::value(&cfg.stable_diffusion.prompt_file)->default_value("prompt"), "Prompt text file used only when inline prompt is empty (default: prompt.txt)")
                    ("stable-diffusion-webui-negative-prompt-file", po::value(&cfg.stable_diffusion.negative_prompt_file)->default_value("negative_prompt"), "Negative prompt text file used when inline negative prompt is empty (default: negative_prompt.txt)")
                    ("stable-diffusion-webui-output-file", po::value(&cfg.stable_diffusion.output_file)->default_value("{{datetime}}.png"), "Save the first generated image as binary data (default: timestamped PNG path)")
                    ("stable-diffusion-webui-prompt", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.stable_diffusion.common.prompt)), "Prompt text; backslash escapes are expanded before prompt macros")
                    ("stable-diffusion-webui-negative-prompt", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.stable_diffusion.common.negative_prompt)), "Negative prompt text; backslash escapes are expanded before prompt macros")
                    ("stable-diffusion-webui-styles", po::value(&cfg.stable_diffusion.common.styles), "Style names sent as the request styles array; may be repeated")
                    ("stable-diffusion-webui-subseed", po::value(&cfg.stable_diffusion.common.subseed)->default_value(-1), "Variation seed sent to Stable Diffusion WebUI (-1 requests a random seed)")
                    ("stable-diffusion-webui-subseed-strength", po::value(&cfg.stable_diffusion.common.subseed_strength)->default_value(0), "Variation strength sent to Stable Diffusion WebUI (default: 0)")
                    ("stable-diffusion-webui-seed-resize-from-height", po::value(&cfg.stable_diffusion.common.seed_resize_from_h)->default_value(-1), "Shared variation-seed source height; -1 leaves it unset")
                    ("stable-diffusion-webui-seed-resize-from-width", po::value(&cfg.stable_diffusion.common.seed_resize_from_w)->default_value(-1), "Shared variation-seed source width; -1 leaves it unset")
                    ("stable-diffusion-webui-sampler-name", po::value(&cfg.stable_diffusion.common.sampler_name)->default_value(""), "Stable Diffusion WebUI sampler name; empty uses the API default")
                    ("stable-diffusion-webui-scheduler", po::value(&cfg.stable_diffusion.common.scheduler)->default_value(""), "Scheduler name; empty uses the selected sampler's server default")
                    ("stable-diffusion-webui-batch-size", po::value(&cfg.stable_diffusion.common.batch_size)->default_value(1)->notifier([](int value)
                        {
                            if (value < 1)
                                throw po::validation_error(po::validation_error::invalid_option_value,
                                    "stable-diffusion-webui-batch-size", std::to_string(value));
                        }), "Number of images generated in each batch (minimum: 1; default: 1)")
                    ("stable-diffusion-webui-iteration-count", po::value(&cfg.stable_diffusion.common.n_iter)->default_value(1), "Number of batches to generate (default: 1)")
                    ("stable-diffusion-webui-steps", po::value(&cfg.stable_diffusion.common.steps)->default_value(50), "Sampling steps per image (default: 50)")
                    ("stable-diffusion-webui-width", po::value(&cfg.stable_diffusion.common.width)->default_value(512), "Image width in pixels (default: 512)")
                    ("stable-diffusion-webui-height", po::value(&cfg.stable_diffusion.common.height)->default_value(512), "Image height in pixels (default: 512)")
                    ("stable-diffusion-webui-restore-faces", po::bool_switch(&cfg.stable_diffusion.common.restore_faces)->default_value(false), "Enable face restoration (default: disabled)")
                    ("stable-diffusion-webui-tiling", po::bool_switch(&cfg.stable_diffusion.common.tiling)->default_value(false), "Enable tileable image generation (default: disabled)")
                    ("stable-diffusion-webui-eta", po::value(&cfg.stable_diffusion.common.eta), "Sampler eta noise multiplier; omitted by default to use the server setting")
                    ("stable-diffusion-webui-denoising-strength", po::value(&cfg.stable_diffusion.common.denoising_strength)->default_value(0.75, "0.75"), "Img2img / high-resolution denoising strength (default: 0.75)")
                    ("stable-diffusion-webui-negative-guidance-minimum-sigma", po::value(&cfg.stable_diffusion.common.s_min_uncond), "Minimum sigma threshold for negative guidance; omitted by default to use the server setting")
                    ("stable-diffusion-webui-sigma-churn", po::value(&cfg.stable_diffusion.common.s_churn), "Sampler sigma churn amount; omitted by default to use the server setting")
                    ("stable-diffusion-webui-sigma-maximum", po::value(&cfg.stable_diffusion.common.s_tmax), "Maximum sigma threshold for stochasticity; omitted by default to use the server setting")
                    ("stable-diffusion-webui-sigma-minimum", po::value(&cfg.stable_diffusion.common.s_tmin), "Minimum sigma threshold for stochasticity; omitted by default to use the server setting")
                    ("stable-diffusion-webui-sigma-noise", po::value(&cfg.stable_diffusion.common.s_noise), "Additional sampler noise multiplier; omitted by default to use the server setting")
                    ("stable-diffusion-webui-override-settings", po::value<std::string>()->notifier(make_to_json_object_notifier(cfg.stable_diffusion.common.override_settings)), "JSON object of per-request WebUI settings to override")
                    ("stable-diffusion-webui-override-settings-restore-afterwards", po::value<bool>(&cfg.stable_diffusion.common.override_settings_restore_afterwards)->default_value(true)->implicit_value(true), "Restore overridden settings after generation (default: true; false keeps changes)")
                    ("stable-diffusion-webui-refiner-checkpoint", po::value(&cfg.stable_diffusion.common.refiner_checkpoint)->default_value(""), "Refiner checkpoint name; empty disables the refiner")
                    ("stable-diffusion-webui-refiner-switch-fraction", po::value(&cfg.stable_diffusion.common.refiner_switch_at)->default_value(0.8, "0.8"), "Refiner switch threshold (default: 0.8; requires a refiner checkpoint; 1 means never)")
                    ("stable-diffusion-webui-disable-extra-networks", po::bool_switch(&cfg.stable_diffusion.common.disable_extra_networks)->default_value(false), "Skip extra-network activation during generation (default: enabled)")
                    ("stable-diffusion-webui-force-task-id", po::value(&cfg.stable_diffusion.common.force_task_id)->default_value(""), "Override the WebUI task ID (default: generate one)")
                    ("stable-diffusion-webui-sampler-index", po::value(&cfg.stable_diffusion.common.sampler_index)->default_value(""), "Stable Diffusion WebUI sampler index")
                    ("stable-diffusion-webui-script-name", po::value(&cfg.stable_diffusion.common.script_name)->default_value(""), "Selectable WebUI script name (default: none)")
                    ("stable-diffusion-webui-script-args", po::value<std::string>()->notifier(make_to_json_notifier(cfg.stable_diffusion.common.script_args)), "JSON array of arguments for --stable-diffusion-webui-script-name")
                    ("stable-diffusion-webui-send-images", po::value<bool>(&cfg.stable_diffusion.common.send_images)->default_value(true)->implicit_value(true), "Include generated images in the response")
                    ("stable-diffusion-webui-save-images", po::bool_switch(&cfg.stable_diffusion.common.save_images)->default_value(false), "Stable Diffusion WebUI save images")
                    ("stable-diffusion-webui-adetailer-enable", po::bool_switch(&cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.ad_enable)->default_value(false), "Stable Diffusion WebUI ADetailer enable")
                    ("stable-diffusion-webui-adetailer-model", po::value(&cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_model)->default_value("face_yolov8n.pt"), "Stable Diffusion WebUI ADetailer model")
                    ("stable-diffusion-webui-adetailer-prompt", po::value(&cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_prompt)->default_value(""), "Stable Diffusion WebUI ADetailer prompt")
                    ("stable-diffusion-webui-adetailer-negative-prompt", po::value(&cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_negative_prompt)->default_value(""), "Stable Diffusion WebUI ADetailer negative prompt")
                    ("stable-diffusion-webui-infotext", po::value(&cfg.stable_diffusion.common.infotext)->default_value(""), "Generation infotext used to fill request fields not explicitly set")
                    ("stable-diffusion-webui-mode", po::value<std::string>()->default_value("txt2img")->notifier([&cfg](const std::string& value) { cfg.stable_diffusion.mode = StringToStableDiffusionMode(value); }), "Generation mode: txt2img (default) or img2img")
                    ("stable-diffusion-webui-txt2img-target", po::value(&cfg.stable_diffusion.txt2img.target)->default_value("/sdapi/v1/txt2img"), "HTTP request target for txt2img (default: /sdapi/v1/txt2img)")
                    ("stable-diffusion-webui-enable-high-resolution", po::bool_switch(&cfg.stable_diffusion.txt2img.enable_hr)->default_value(false), "Enable txt2img Highres. fix second pass (default: disabled)")
                    ("stable-diffusion-webui-high-resolution-scale", po::value(&cfg.stable_diffusion.txt2img.hr_scale)->default_value(2.0)->notifier([](double value)
                        {
                            if (!std::isfinite(value) || value <= 0.0)
                                throw po::validation_error(po::validation_error::invalid_option_value,
                                    "stable-diffusion-webui-high-resolution-scale", std::to_string(value));
                        }), "High-resolution scale factor (minimum: positive finite value; default: 2.0)")
                    ("stable-diffusion-webui-high-resolution-upscaler", po::value(&cfg.stable_diffusion.txt2img.hr_upscaler)->default_value(""), "Upscaler for the high-resolution pass (default: server selection)")
                    ("stable-diffusion-webui-high-resolution-second-pass-steps", po::value(&cfg.stable_diffusion.txt2img.hr_second_pass_steps)->default_value(0)->notifier([](int value)
                        {
                            if (value < 0)
                                throw po::validation_error(po::validation_error::invalid_option_value,
                                    "stable-diffusion-webui-high-resolution-second-pass-steps", std::to_string(value));
                        }), "Sampling steps for the high-resolution pass (minimum: 0; default: 0)")
                    ("stable-diffusion-webui-high-resolution-resize-width", po::value(&cfg.stable_diffusion.txt2img.hr_resize_x)->default_value(0), "Target width for high-resolution resizing")
                    ("stable-diffusion-webui-high-resolution-resize-height", po::value(&cfg.stable_diffusion.txt2img.hr_resize_y)->default_value(0), "Target height for high-resolution resizing")
                    ("stable-diffusion-webui-img2img-target", po::value(&cfg.stable_diffusion.img2img.target)->default_value("/sdapi/v1/img2img"), "Stable Diffusion WebUI img2img target")
                    ("stable-diffusion-webui-initial-images", po::value(&cfg.stable_diffusion.img2img.init_images)->multitoken(), "Local input image file(s) for image-to-image generation")
                    ("stable-diffusion-webui-img2img-seed-resize-from-height", po::value(&cfg.stable_diffusion.img2img.seed_resize_from_h)->default_value(-1), "img2img seed resize source height; -1 uses the shared seed resize height")
                    ("stable-diffusion-webui-img2img-seed-resize-from-width", po::value(&cfg.stable_diffusion.img2img.seed_resize_from_w)->default_value(-1), "img2img seed resize source width; -1 uses the shared seed resize width")
                    ("stable-diffusion-webui-resize-mode", po::value(&cfg.stable_diffusion.img2img.resize_mode)->default_value(0), "Stable Diffusion WebUI img2img resize_mode [0 - 3] (0: Just resize, 1: Crop and resize, 2: Resize and fill, 3: Just resize (latent upscale))")
                    ("stable-diffusion-webui-image-guidance-scale", po::value<double>()->notifier([&cfg](double value)
                        {
                            if (!std::isfinite(value))
                                throw po::validation_error(po::validation_error::invalid_option_value,
                                    "stable-diffusion-webui-image-guidance-scale", std::to_string(value));
                            cfg.stable_diffusion.img2img.image_cfg_scale = value;
                        }), "Stable Diffusion WebUI image-to-image classifier-free guidance scale (finite; omitted by default)")
                    ("stable-diffusion-webui-mask", po::value(&cfg.stable_diffusion.img2img.mask)->default_value(""), "Local image file used as the Stable Diffusion WebUI img2img mask")
                    ("stable-diffusion-webui-mask-blur-x", po::value<int>()->notifier([&cfg](int value) { cfg.stable_diffusion.img2img.mask_blur_x = value; }), "Horizontal Gaussian blur sigma for the Stable Diffusion WebUI img2img mask; omitted by default")
                    ("stable-diffusion-webui-mask-blur-y", po::value<int>()->notifier([&cfg](int value) { cfg.stable_diffusion.img2img.mask_blur_y = value; }), "Vertical Gaussian blur sigma for the Stable Diffusion WebUI img2img mask; omitted by default")
                    ("stable-diffusion-webui-mask-blur", po::value<int>()->notifier([&cfg](int value) { cfg.stable_diffusion.img2img.mask_blur = value; }), "Combined Stable Diffusion WebUI img2img mask blur; conflicts with explicit axis values")
                    ("stable-diffusion-webui-mask-round", po::value<bool>(&cfg.stable_diffusion.img2img.mask_round)->default_value(true)->implicit_value(true), "Round the inpainting mask")
                    ("stable-diffusion-webui-inpainting-fill", po::value(&cfg.stable_diffusion.img2img.inpainting_fill)->default_value(0), "Stable Diffusion WebUI img2img inpainting_fill")
                    ("stable-diffusion-webui-inpaint-full-resolution", po::value<bool>(&cfg.stable_diffusion.img2img.inpaint_full_res)->default_value(true)->implicit_value(true), "Use full-resolution inpainting")
                    ("stable-diffusion-webui-inpaint-full-resolution-padding", po::value(&cfg.stable_diffusion.img2img.inpaint_full_res_padding)->default_value(0), "Padding around the full-resolution inpainting area")
                    ("stable-diffusion-webui-inpainting-mask-invert", po::value(&cfg.stable_diffusion.img2img.inpainting_mask_invert)->default_value(0), "Stable Diffusion WebUI img2img inpainting_mask_invert")
                    ("stable-diffusion-webui-initial-noise-multiplier", po::value<double>()->notifier([&cfg](double value)
                        {
                            if (!std::isfinite(value))
                                throw po::validation_error(po::validation_error::invalid_option_value,
                                    "stable-diffusion-webui-initial-noise-multiplier", std::to_string(value));
                            cfg.stable_diffusion.img2img.initial_noise_multiplier = value;
                        }), "Stable Diffusion WebUI img2img initial_noise_multiplier (finite; omitted by default)")
                    ("stable-diffusion-webui-abg-remover-enable", po::bool_switch(&cfg.stable_diffusion.abg_remover_enable)->default_value(false), "Stable Diffusion WebUI ABG Remover enable")
                    ;

                po::options_description sb_generation_options("Style-Bert-VITS2 voice generation (style-bert-vits2)");
                sb_generation_options.add_options()
                    ("style-bert-vits2-host", po::value(&cfg.sb.host)->default_value("localhost"), "Style-Bert-VITS2 host")
                    ("style-bert-vits2-port", po::value(&cfg.sb.port)->default_value("5000"), "Style-Bert-VITS2 port")
                    ("style-bert-vits2-target", po::value(&cfg.sb.target)->default_value("/voice"), "Style-Bert-VITS2 voice API endpoint path")
                    ("style-bert-vits2-audio-target", po::value(&cfg.sb.audio_target)->default_value("/tools/get_audio"), "Style-Bert-VITS2 audio download API endpoint path")
                    ("style-bert-vits2-audio-path", po::value(&cfg.sb.audio_path)->default_value(""), "Style-Bert-VITS2 server-side WAV path to retrieve instead of generating speech")
                    ("style-bert-vits2-text-file", po::value(&cfg.sb.text_file)->default_value("text"), "Style-Bert-VITS2 text file")
                    ("style-bert-vits2-text", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.sb.text)), "Inline text (takes precedence over text file; empty uses the file)")
                    ("style-bert-vits2-encoding", po::value(&cfg.sb.encoding)->default_value(""), "Character encoding used by the server to percent-decode text")
                    ("style-bert-vits2-model-name", po::value(&cfg.sb.model_name)->default_value(""), "Style-Bert-VITS2 model name (takes precedence over model id)")
                    ("style-bert-vits2-model-id", po::value(&cfg.sb.model_id)->default_value(0), "Style-Bert-VITS2 model id (used when model name is empty)")
                    ("style-bert-vits2-speaker-name", po::value(&cfg.sb.speaker_name)->default_value(""), "Style-Bert-VITS2 speaker name (takes precedence over speaker id)")
                    ("style-bert-vits2-speaker-id", po::value(&cfg.sb.speaker_id)->default_value(0), "Style-Bert-VITS2 speaker id (used when speaker name is empty)")
                    ("style-bert-vits2-stochastic-duration-predictor-ratio", po::value(&cfg.sb.sdp_ratio)->default_value(0.2, "0.2"), "Duration/SDP blend (0=DP, 1=SDP; higher values vary tempo more)")
                    ("style-bert-vits2-noise", po::value(&cfg.sb.noise)->default_value(0.6, "0.6"), "Duration predictor noise (higher values increase randomness)")
                    ("style-bert-vits2-stochastic-duration-predictor-noise-scale", po::value(&cfg.sb.noisew)->default_value(0.8, "0.8"), "SDP noise scale (higher values vary pronunciation timing more)")
                    ("style-bert-vits2-length", po::value(&cfg.sb.length)->default_value(1), "Style-Bert-VITS2 length")
                    ("style-bert-vits2-language", po::value(&cfg.sb.language)->default_value("")->notifier([](const std::string& value)
                        {
                            if (!value.empty() && value != "JP" && value != "EN" && value != "ZH")
                                throw po::validation_error(po::validation_error::invalid_option_value, "style-bert-vits2-language", value);
                        }), "Language code (JP, EN, ZH); empty uses the server configuration")
                    ("style-bert-vits2-auto-split", po::value<bool>(&cfg.sb.auto_split)->default_value(true)->implicit_value(true), "Automatically split text for synthesis")
                    ("style-bert-vits2-split-interval", po::value(&cfg.sb.split_interval)->default_value(0.5, "0.5")->notifier([](double value)
                        {
                            if (!std::isfinite(value) || value < 0.0)
                                throw po::validation_error(po::validation_error::invalid_option_value,
                                    "style-bert-vits2-split-interval", std::to_string(value));
                        }), "Silence between split lines in seconds (finite, nonnegative; default: 0.5)")
                    ("style-bert-vits2-assist-text", po::value(&cfg.sb.assist_text)->default_value(""), "Style-Bert-VITS2 assist text")
                    ("style-bert-vits2-assist-text-weight", po::value(&cfg.sb.assist_text_weight)->default_value(1), "Style-Bert-VITS2 assist text weight")
                    ("style-bert-vits2-style", po::value(&cfg.sb.style)->default_value(""), "Model style name; empty uses the upstream Neutral default")
                    ("style-bert-vits2-style-weight", po::value(&cfg.sb.style_weight)->default_value(1), "Style-Bert-VITS2 style weight")
                    ("style-bert-vits2-reference-audio-path", po::value(&cfg.sb.reference_audio_path)->default_value(""), "Style-Bert-VITS2 server-side reference audio path")

                    ;

                po::options_description sb_output_options("Style-Bert-VITS2 synthesis output");
                sb_output_options.add_options()
                    ("style-bert-vits2-output-file", po::value(&cfg.sb.output_file)->default_value("{{datetime}}.wav"), "Style-Bert-VITS2 output WAV");

                po::options_description sb_editor_dictionary_options("Style-Bert-VITS2 Editor dictionary");
                sb_editor_dictionary_options.add_options()
                    ("style-bert-vits2-editor-word-id", po::value(&cfg.sb.editor_word_id)->default_value(""), "Style-Bert-VITS2 Editor user dictionary word UUID");

                if (all_options || (command == "generate" && backend == "stable-diffusion-webui")) target.add(stable_diffusion_generation_options);
                if (all_options || (command == "generate" && backend == "style-bert-vits2")) target.add(sb_generation_options);
                if (all_options || (command == "generate" && backend == "style-bert-vits2")
                    || (command == "editor" && (action == "synthesis" || action == "multi-synthesis"))) target.add(sb_output_options);
                if (all_options || (command == "editor" && (action == "dictionary-update" || action == "dictionary-delete"))) target.add(sb_editor_dictionary_options);
            }
        }
    }
}
