#include <string>
#include <string_view>
#include <vector>

#include <boost/program_options.hpp>
#include "nlohmann/json.hpp"

#include "command_line_generation_backend_options_internal.hpp"
#include "config.hpp"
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
                    return [&ref](const std::string& value) { ref = nlohmann::json::parse(value); };
                };
                const auto make_unescape_string_notifier = [](auto& ref)
                {
                    return [&ref](const auto& value) { ref = string_utils::UnescapeString(value); };
                };
                po::options_description stable_diffusion_generation_options("Stable Diffusion generation");
                stable_diffusion_generation_options.add_options()
                    ("stable-diffusion-webui-generation-options", po::value(&cfg.stable_diffusion.generation_options)->default_value(""), "Additional A1111 txt2img/img2img request fields as a JSON object")
                    ("stable-diffusion-webui-prompt-file", po::value(&cfg.stable_diffusion.prompt_file)->default_value("prompt"), "Stable Diffusion WebUI prompt file")
                    ("stable-diffusion-webui-negative-prompt-file", po::value(&cfg.stable_diffusion.negative_prompt_file)->default_value("negative_prompt"), "Stable Diffusion WebUI negative prompt file")
                    ("stable-diffusion-webui-output-file", po::value(&cfg.stable_diffusion.output_file)->default_value("{{datetime}}.png"), "Stable Diffusion WebUI output PNG file")
                    ("stable-diffusion-webui-prompt", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.stable_diffusion.common.prompt)), "Stable Diffusion WebUI prompt")
                    ("stable-diffusion-webui-negative-prompt", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.stable_diffusion.common.negative_prompt)), "Stable Diffusion WebUI negative prompt")
                    ("stable-diffusion-webui-styles", po::value(&cfg.stable_diffusion.common.styles), "Stable Diffusion WebUI styles")
                    ("stable-diffusion-webui-subseed", po::value(&cfg.stable_diffusion.common.subseed)->default_value(-1), "Stable Diffusion WebUI subseed")
                    ("stable-diffusion-webui-subseed-strength", po::value(&cfg.stable_diffusion.common.subseed_strength)->default_value(0), "Stable Diffusion WebUI subseed strength")
                    ("stable-diffusion-webui-seed-resize-from-height", po::value(&cfg.stable_diffusion.common.seed_resize_from_h)->default_value(-1), "Stable Diffusion WebUI seed resize from height")
                    ("stable-diffusion-webui-seed-resize-from-width", po::value(&cfg.stable_diffusion.common.seed_resize_from_w)->default_value(-1), "Stable Diffusion WebUI seed resize from width")
                    ("stable-diffusion-webui-sampler-name", po::value(&cfg.stable_diffusion.common.sampler_name)->default_value("Euler a"), "Stable Diffusion WebUI sampler name")
                    ("stable-diffusion-webui-scheduler", po::value(&cfg.stable_diffusion.common.scheduler)->default_value("Automatic"), "Stable Diffusion WebUI scheduler")
                    ("stable-diffusion-webui-batch-size", po::value(&cfg.stable_diffusion.common.batch_size)->default_value(1), "Stable Diffusion WebUI batch size")
                    ("stable-diffusion-webui-iteration-count", po::value(&cfg.stable_diffusion.common.n_iter)->default_value(1), "Stable Diffusion WebUI iteration count")
                    ("stable-diffusion-webui-steps", po::value(&cfg.stable_diffusion.common.steps)->default_value(30), "Stable Diffusion WebUI steps")
                    ("stable-diffusion-webui-width", po::value(&cfg.stable_diffusion.common.width)->default_value(1024), "Stable Diffusion WebUI image width")
                    ("stable-diffusion-webui-height", po::value(&cfg.stable_diffusion.common.height)->default_value(1024), "Stable Diffusion WebUI image height")
                    ("stable-diffusion-webui-restore-faces", po::bool_switch(&cfg.stable_diffusion.common.restore_faces)->default_value(false), "Stable Diffusion WebUI restore faces")
                    ("stable-diffusion-webui-tiling", po::bool_switch(&cfg.stable_diffusion.common.tiling)->default_value(false), "Stable Diffusion WebUI tiling")
                    ("stable-diffusion-webui-do-not-save-samples", po::bool_switch(&cfg.stable_diffusion.common.do_not_save_samples)->default_value(false), "Stable Diffusion WebUI do not save samples")
                    ("stable-diffusion-webui-do-not-save-grid", po::bool_switch(&cfg.stable_diffusion.common.do_not_save_grid)->default_value(false), "Stable Diffusion WebUI do not save grid")
                    ("stable-diffusion-webui-eta", po::value(&cfg.stable_diffusion.common.eta)->default_value(0), "Stable Diffusion WebUI eta")
                    ("stable-diffusion-webui-denoising-strength", po::value(&cfg.stable_diffusion.common.denoising_strength)->default_value(0.75, "0.75"), "Stable Diffusion WebUI denoising strength")
                    ("stable-diffusion-webui-negative-guidance-minimum-sigma", po::value(&cfg.stable_diffusion.common.s_min_uncond)->default_value(0), "Minimum sigma for negative guidance")
                    ("stable-diffusion-webui-sigma-churn", po::value(&cfg.stable_diffusion.common.s_churn)->default_value(0), "Sampler sigma churn")
                    ("stable-diffusion-webui-sigma-maximum", po::value(&cfg.stable_diffusion.common.s_tmax)->default_value(0), "Maximum sigma for the sampler")
                    ("stable-diffusion-webui-sigma-minimum", po::value(&cfg.stable_diffusion.common.s_tmin)->default_value(0), "Minimum sigma for the sampler")
                    ("stable-diffusion-webui-sigma-noise", po::value(&cfg.stable_diffusion.common.s_noise)->default_value(1), "Sampler sigma noise")
                    ("stable-diffusion-webui-override-settings", po::value<std::string>()->notifier(make_to_json_notifier(cfg.stable_diffusion.common.override_settings)), "Stable Diffusion WebUI override settings")
                    ("stable-diffusion-webui-override-settings-restore-afterwards", po::value<bool>(&cfg.stable_diffusion.common.override_settings_restore_afterwards)->default_value(true)->implicit_value(true), "Restore overridden settings after generation")
                    ("stable-diffusion-webui-refiner-checkpoint", po::value(&cfg.stable_diffusion.common.refiner_checkpoint)->default_value(""), "Stable Diffusion WebUI refiner checkpoint")
                    ("stable-diffusion-webui-refiner-switch-fraction", po::value(&cfg.stable_diffusion.common.refiner_switch_at)->default_value(0.8, "0.8"), "Fraction of sampling steps at which to switch to the refiner")
                    ("stable-diffusion-webui-disable-extra-networks", po::bool_switch(&cfg.stable_diffusion.common.disable_extra_networks)->default_value(false), "Stable Diffusion WebUI disable extra networks")
                    ("stable-diffusion-webui-comments", po::value(&cfg.stable_diffusion.common.comments)->default_value(""), "Stable Diffusion WebUI comments")
                    ("stable-diffusion-webui-force-task-id", po::value(&cfg.stable_diffusion.common.force_task_id)->default_value(""), "Stable Diffusion WebUI force task id")
                    ("stable-diffusion-webui-sampler-index", po::value(&cfg.stable_diffusion.common.sampler_index)->default_value(""), "Stable Diffusion WebUI sampler index")
                    ("stable-diffusion-webui-script-name", po::value(&cfg.stable_diffusion.common.script_name)->default_value(""), "Stable Diffusion WebUI script name")
                    ("stable-diffusion-webui-script-args", po::value<std::string>()->notifier(make_to_json_notifier(cfg.stable_diffusion.common.script_args)), "Stable Diffusion WebUI script_args")
                    ("stable-diffusion-webui-send-images", po::value<bool>(&cfg.stable_diffusion.common.send_images)->default_value(true)->implicit_value(true), "Include generated images in the response")
                    ("stable-diffusion-webui-save-images", po::bool_switch(&cfg.stable_diffusion.common.save_images)->default_value(false), "Stable Diffusion WebUI save images")
                    ("stable-diffusion-webui-adetailer-enable", po::bool_switch(&cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.ad_enable)->default_value(false), "Stable Diffusion WebUI ADetailer enable")
                    ("stable-diffusion-webui-adetailer-model", po::value(&cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_model)->default_value("face_yolov8n.pt"), "Stable Diffusion WebUI ADetailer model")
                    ("stable-diffusion-webui-adetailer-prompt", po::value(&cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_prompt)->default_value(""), "Stable Diffusion WebUI ADetailer prompt")
                    ("stable-diffusion-webui-adetailer-negative-prompt", po::value(&cfg.stable_diffusion.common.alwayson_scripts.adetailer_parameters.args1.ad_negative_prompt)->default_value(""), "Stable Diffusion WebUI ADetailer negative prompt")
                    ("stable-diffusion-webui-infotext", po::value(&cfg.stable_diffusion.common.infotext)->default_value(""), "Stable Diffusion WebUI infotext")
                    ("stable-diffusion-webui-mode", po::value<std::string>()->default_value("txt2img")->notifier([&cfg](const std::string& value) { cfg.stable_diffusion.mode = StringToStableDiffusionMode(value); }), "Stable Diffusion WebUI mode (txt2img | img2img)")
                    ("stable-diffusion-webui-txt2img-target", po::value(&cfg.stable_diffusion.txt2img.target)->default_value("/sdapi/v1/txt2img"), "Stable Diffusion WebUI txt2img target")
                    ("stable-diffusion-webui-enable-high-resolution", po::bool_switch(&cfg.stable_diffusion.txt2img.enable_hr)->default_value(false), "Enable high-resolution generation")
                    ("stable-diffusion-webui-first-pass-image", po::value(&cfg.stable_diffusion.txt2img.firstpass_image)->default_value(""), "Local image file used as the first-pass image")
                    ("stable-diffusion-webui-first-phase-width", po::value(&cfg.stable_diffusion.txt2img.firstphase_width)->default_value(0), "Width of the first generation phase")
                    ("stable-diffusion-webui-first-phase-height", po::value(&cfg.stable_diffusion.txt2img.firstphase_height)->default_value(0), "Height of the first generation phase")
                    ("stable-diffusion-webui-high-resolution-scale", po::value(&cfg.stable_diffusion.txt2img.hr_scale)->default_value(0), "High-resolution scale factor")
                    ("stable-diffusion-webui-high-resolution-upscaler", po::value(&cfg.stable_diffusion.txt2img.hr_upscaler)->default_value("SwinIR_4x"), "Upscaler for the high-resolution pass")
                    ("stable-diffusion-webui-high-resolution-second-pass-steps", po::value(&cfg.stable_diffusion.txt2img.hr_second_pass_steps)->default_value(0), "Sampling steps for the high-resolution pass")
                    ("stable-diffusion-webui-high-resolution-resize-width", po::value(&cfg.stable_diffusion.txt2img.hr_resize_x)->default_value(0), "Target width for high-resolution resizing")
                    ("stable-diffusion-webui-high-resolution-resize-height", po::value(&cfg.stable_diffusion.txt2img.hr_resize_y)->default_value(0), "Target height for high-resolution resizing")
                    ("stable-diffusion-webui-high-resolution-checkpoint-name", po::value(&cfg.stable_diffusion.txt2img.hr_checkpoint_name)->default_value(""), "Checkpoint for the high-resolution pass")
                    ("stable-diffusion-webui-img2img-target", po::value(&cfg.stable_diffusion.img2img.target)->default_value("/sdapi/v1/img2img"), "Stable Diffusion WebUI img2img target")
                    ("stable-diffusion-webui-initial-images", po::value(&cfg.stable_diffusion.img2img.init_images)->multitoken(), "Local input image file(s) for image-to-image generation")
                    ("stable-diffusion-webui-img2img-seed-resize-from-height", po::value(&cfg.stable_diffusion.img2img.seed_resize_from_h)->default_value(-1), "img2img seed resize source height; -1 uses the shared seed resize height")
                    ("stable-diffusion-webui-img2img-seed-resize-from-width", po::value(&cfg.stable_diffusion.img2img.seed_resize_from_w)->default_value(-1), "img2img seed resize source width; -1 uses the shared seed resize width")
                    ("stable-diffusion-webui-resize-mode", po::value(&cfg.stable_diffusion.img2img.resize_mode)->default_value(0), "Stable Diffusion WebUI img2img resize_mode [0 - 3] (0: Just resize, 1: Crop and resize, 2: Resize and fill, 3: Just resize)")
                    ("stable-diffusion-webui-image-guidance-scale", po::value(&cfg.stable_diffusion.img2img.image_cfg_scale)->default_value(1.0), "Stable Diffusion WebUI image-to-image classifier-free guidance scale")
                    ("stable-diffusion-webui-mask", po::value(&cfg.stable_diffusion.img2img.mask)->default_value(""), "Local image file used as the Stable Diffusion WebUI img2img mask")
                    ("stable-diffusion-webui-mask-blur-x", po::value(&cfg.stable_diffusion.img2img.mask_blur_x)->default_value(4), "Stable Diffusion WebUI img2img mask_blur_x")
                    ("stable-diffusion-webui-mask-blur-y", po::value(&cfg.stable_diffusion.img2img.mask_blur_y)->default_value(4), "Stable Diffusion WebUI img2img mask_blur_y")
                    ("stable-diffusion-webui-mask-blur", po::value(&cfg.stable_diffusion.img2img.mask_blur)->default_value(4), "Stable Diffusion WebUI img2img mask_blur")
                    ("stable-diffusion-webui-mask-round", po::value<bool>(&cfg.stable_diffusion.img2img.mask_round)->default_value(true)->implicit_value(true), "Round the inpainting mask")
                    ("stable-diffusion-webui-inpainting-fill", po::value(&cfg.stable_diffusion.img2img.inpainting_fill)->default_value(0), "Stable Diffusion WebUI img2img inpainting_fill")
                    ("stable-diffusion-webui-inpaint-full-resolution", po::value<bool>(&cfg.stable_diffusion.img2img.inpaint_full_res)->default_value(true)->implicit_value(true), "Use full-resolution inpainting")
                    ("stable-diffusion-webui-inpaint-full-resolution-padding", po::value(&cfg.stable_diffusion.img2img.inpaint_full_res_padding)->default_value(0), "Padding around the full-resolution inpainting area")
                    ("stable-diffusion-webui-inpainting-mask-invert", po::value(&cfg.stable_diffusion.img2img.inpainting_mask_invert)->default_value(0), "Stable Diffusion WebUI img2img inpainting_mask_invert")
                    ("stable-diffusion-webui-initial-noise-multiplier", po::value(&cfg.stable_diffusion.img2img.initial_noise_multiplier)->default_value(1.0), "Stable Diffusion WebUI img2img initial_noise_multiplier")
                    ("stable-diffusion-webui-latent-mask", po::value(&cfg.stable_diffusion.img2img.latent_mask)->default_value(""), "Local image file used as the Stable Diffusion WebUI img2img latent mask")
                    ("stable-diffusion-webui-abg-remover-enable", po::bool_switch(&cfg.stable_diffusion.abg_remover_enable)->default_value(false), "Stable Diffusion WebUI ABG Remover enable")
                    ;

                po::options_description sb_generation_options("Style-Bert-VITS2 voice generation (style-bert-vits2)");
                sb_generation_options.add_options()
                    ("style-bert-vits2-host", po::value(&cfg.sb.host)->default_value("localhost"), "Style-Bert-VITS2 host")
                    ("style-bert-vits2-port", po::value(&cfg.sb.port)->default_value("5001"), "Style-Bert-VITS2 port")
                    ("style-bert-vits2-target", po::value(&cfg.sb.target)->default_value("/voice"), "Style-Bert-VITS2 voice API endpoint path")
                    ("style-bert-vits2-audio-target", po::value(&cfg.sb.audio_target)->default_value("/tools/get_audio"), "Style-Bert-VITS2 audio download API endpoint path")
                    ("style-bert-vits2-audio-path", po::value(&cfg.sb.audio_path)->default_value(""), "Style-Bert-VITS2 server-side WAV path to retrieve instead of generating speech")
                    ("style-bert-vits2-text-file", po::value(&cfg.sb.text_file)->default_value("text"), "Style-Bert-VITS2 text file")
                    ("style-bert-vits2-text", po::value<std::string>()->default_value("")->notifier(make_unescape_string_notifier(cfg.sb.text)), "Style-Bert-VITS2 text")
                    ("style-bert-vits2-encoding", po::value(&cfg.sb.encoding)->default_value(""), "Style-Bert-VITS2 text URL decoding encoding")
                    ("style-bert-vits2-model-name", po::value(&cfg.sb.model_name)->default_value(""), "Style-Bert-VITS2 model name")
                    ("style-bert-vits2-model-id", po::value(&cfg.sb.model_id)->default_value(0), "Style-Bert-VITS2 model id")
                    ("style-bert-vits2-speaker-name", po::value(&cfg.sb.speaker_name)->default_value(""), "Style-Bert-VITS2 speaker name")
                    ("style-bert-vits2-speaker-id", po::value(&cfg.sb.speaker_id)->default_value(0), "Style-Bert-VITS2 speaker id")
                    ("style-bert-vits2-stochastic-duration-predictor-ratio", po::value(&cfg.sb.sdp_ratio)->default_value(0.2, "0.2"), "Style-Bert-VITS2 stochastic duration predictor ratio")
                    ("style-bert-vits2-noise", po::value(&cfg.sb.noise)->default_value(0.6, "0.6"), "Style-Bert-VITS2 noise")
                    ("style-bert-vits2-stochastic-duration-predictor-noise-scale", po::value(&cfg.sb.noisew)->default_value(0.8, "0.8"), "Style-Bert-VITS2 stochastic duration predictor noise scale")
                    ("style-bert-vits2-length", po::value(&cfg.sb.length)->default_value(1), "Style-Bert-VITS2 length")
                    ("style-bert-vits2-language", po::value(&cfg.sb.language)->default_value(""), "Style-Bert-VITS2 language")
                    ("style-bert-vits2-auto-split", po::value<bool>(&cfg.sb.auto_split)->default_value(true)->implicit_value(true), "Automatically split text for synthesis")
                    ("style-bert-vits2-split-interval", po::value(&cfg.sb.split_interval)->default_value(0.5, "0.5"), "Style-Bert-VITS2 split interval")
                    ("style-bert-vits2-assist-text", po::value(&cfg.sb.assist_text)->default_value(""), "Style-Bert-VITS2 assist text")
                    ("style-bert-vits2-assist-text-weight", po::value(&cfg.sb.assist_text_weight)->default_value(1), "Style-Bert-VITS2 assist text weight")
                    ("style-bert-vits2-style", po::value(&cfg.sb.style)->default_value(""), "Style-Bert-VITS2 style")
                    ("style-bert-vits2-style-weight", po::value(&cfg.sb.style_weight)->default_value(1), "Style-Bert-VITS2 style weight")
                    ("style-bert-vits2-reference-audio-path", po::value(&cfg.sb.reference_audio_path)->default_value(""), "Style-Bert-VITS2 reference audio path")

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
