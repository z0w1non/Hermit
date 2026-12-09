#include <string>
#include <string_view>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options/variables_map.hpp>
#include <nlohmann/json.hpp>

#include "cli/command_line_api_options_internal.hpp"
#include "config.hpp"

namespace hermit
{
    namespace command_line::internal
    {
        ParseResult ConfigureImageCommand(Config& cfg, const boost::program_options::variables_map& vm,
            const std::string_view action)
        {
            const auto backend_option{ vm.find("backend") };
            if ((action != "generate" && action != "edit" && action != "segment" && action != "interrogate" && action != "progress" && action != "cached-result"
                && action != "options" && action != "latent-upscale-modes"
                && action != "models" && action != "samplers" && action != "schedulers" && action != "upscalers" && action != "upscale" && action != "upscale-batch")
                || backend_option == vm.end())
            {
                boost::nowide::cerr << "images <generate|edit|segment|interrogate|progress|cached-result|options|latent-upscale-modes|models|samplers|schedulers|upscalers|upscale|upscale-batch> は対応する --backend が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if ((action == "generate" || action == "edit") && cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "images には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const std::string backend{ backend_option->second.as<std::string>() };
            if (action == "generate" && backend == "text-generation-webui")
            {
                cfg.llm.backend_name = "text-generation-webui";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5000" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kCreateTgImageGeneration;
            }
            else if (action == "generate" && backend == "koboldcpp")
            {
                if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/images/generations"
                    && cfg.llm.api_path != "/images/generations" && cfg.llm.api_path != "/sdapi/v1/txt2img")
                {
                    boost::nowide::cerr << "images generate --backend koboldcpp の --http-path は /v1/images/generations、/images/generations、または /sdapi/v1/txt2img です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "koboldcpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kCreateKcImageGeneration;
            }
            else if (action == "generate" && backend == "vllm")
            {
                if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/images/generations")
                {
                    boost::nowide::cerr << "images generate --backend vllm の endpoint は /v1/images/generations 固定です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                    || !cfg.llm.audio_file.empty() || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty())
                {
                    boost::nowide::cerr << "images generate --backend vllm は --request-json を使い、raw body と media input は受け付けません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const ParseResult model_result{ ApplyModelOption(cfg, vm, "images") };
                if (model_result != ParseResult::kSuccess) return model_result;
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kCreateVllmOmniImageGeneration;
            }
            else if (action == "segment" && backend == "vllm")
            {
                if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/images/segmentations")
                {
                    boost::nowide::cerr << "images segment --backend vllm の endpoint は /v1/images/segmentations 固定です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty()
                    || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                    || !cfg.llm.audio_file.empty() || !cfg.llm.video_file.empty())
                {
                    boost::nowide::cerr << "images segment --backend vllm は単一の --input-image を使う multipart request です。raw body や他の media input は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const ParseResult model_result{ ApplyModelOption(cfg, vm, "images") };
                if (model_result != ParseResult::kSuccess) return model_result;
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kSegmentVllmOmniImage;
            }
            else if (action == "edit" && backend == "vllm")
            {
                if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/images/edits")
                {
                    boost::nowide::cerr << "images edit --backend vllm の endpoint は /v1/images/edits 固定です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                    || !cfg.llm.audio_file.empty() || !cfg.llm.video_file.empty())
                {
                    boost::nowide::cerr << "images edit --backend vllm は multipart request を内部生成します。raw body や他の media input は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                const ParseResult model_result{ ApplyModelOption(cfg, vm, "images") };
                if (model_result != ParseResult::kSuccess) return model_result;
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kEditVllmOmniImage;
            }
            else if (action == "edit" && backend == "koboldcpp")
            {
                if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/images/edits"
                    && cfg.llm.api_path != "/images/edits" && cfg.llm.api_path != "/sdapi/v1/img2img")
                {
                    boost::nowide::cerr << "images edit --backend koboldcpp の --http-path は /v1/images/edits、/images/edits、または /sdapi/v1/img2img です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.image_file.empty() && cfg.llm.image_files.empty())
                {
                    boost::nowide::cerr << "images edit には --input-image または --input-images が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                {
                    boost::nowide::cerr << "images edit は POST multipart request を内部生成します。--http-method、--request-body-file、--request-content-type は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "koboldcpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kEditKcImage;
            }
            else if (action == "interrogate" && backend == "koboldcpp")
            {
                if (cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty())
                {
                    boost::nowide::cerr << "images interrogate には --input-image を1つ指定してください。追加画像と mask は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                {
                    boost::nowide::cerr << "images interrogate は POST JSON request を内部生成します。--http-method、--request-body-file、--request-content-type は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "koboldcpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kInterrogateKcImage;
            }
            else if (action == "progress" && backend == "koboldcpp")
            {
                if (!cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty())
                {
                    boost::nowide::cerr << "images progress は画像ファイルを受け取りません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                {
                    boost::nowide::cerr << "images progress は GET 専用で body/method/content-type の override はできません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "koboldcpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kGetKcImageProgress;
            }
            else if (action == "cached-result" && backend == "koboldcpp")
            {
                bool valid_cached_result_request{};
                if (!cfg.llm.api_options.empty())
                {
                    try
                    {
                        const nlohmann::json request = nlohmann::json::parse(cfg.llm.api_options);
                        valid_cached_result_request = request.is_object() && request.size() == 1U
                            && request.contains("genkey") && request.at("genkey").is_string()
                            && !request.at("genkey").get_ref<const std::string&>().empty();
                    }
                    catch (const nlohmann::json::exception&)
                    {
                        valid_cached_result_request = false;
                    }
                }
                if (!valid_cached_result_request || !cfg.llm.image_file.empty() || !cfg.llm.image_files.empty()
                    || !cfg.llm.image_mask_file.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                {
                    boost::nowide::cerr << "images cached-result には --request-json {\"genkey\":\"...\"}（genkey のみを含む object、空でない string）が必要です。image input と HTTP body override は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "koboldcpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kGetKcImageResult;
            }
            else if (action == "upscale" && backend == "koboldcpp")
            {
                if (cfg.llm.api_path != "/" && cfg.llm.api_path != "/sdapi/v1/upscale"
                    && cfg.llm.api_path != "/sdapi/v1/extra-single-image")
                {
                    boost::nowide::cerr << "images upscale --backend koboldcpp の --http-path は /sdapi/v1/upscale または /sdapi/v1/extra-single-image です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty())
                {
                    boost::nowide::cerr << "images upscale には --input-image を1つ指定してください。追加画像と mask は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                {
                    boost::nowide::cerr << "images upscale は POST JSON request を内部生成します。--http-method、--request-body-file、--request-content-type は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "koboldcpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kUpscaleKcImage;
            }
            else if (action == "upscale-batch" && backend == "koboldcpp")
            {
                if ((cfg.llm.image_file.empty() && cfg.llm.image_files.size() < 2U)
                    || (!cfg.llm.image_file.empty() && cfg.llm.image_files.empty()) || !cfg.llm.image_mask_file.empty())
                {
                    boost::nowide::cerr << "images upscale-batch には --input-image と1件以上の --input-images、または2件以上の --input-images が必要です。mask は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                {
                    boost::nowide::cerr << "images upscale-batch は POST JSON request を内部生成します。--http-method、--request-body-file、--request-content-type は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "koboldcpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kUpscaleKcImagesBatch;
            }
            else if ((action == "models" || action == "options" || action == "latent-upscale-modes" || action == "samplers"
                || action == "schedulers" || action == "upscalers") && backend == "koboldcpp")
            {
                if (!cfg.llm.image_file.empty() || !cfg.llm.image_files.empty() || !cfg.llm.image_mask_file.empty()
                    || !cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                {
                    boost::nowide::cerr << "images " << action << " は body/options/image input を受け取りません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "koboldcpp";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
                cfg.command_mode = action == "models" ? CommandMode::kListKcImageModels
                    : action == "options" ? CommandMode::kGetKcImageOptions
                    : action == "latent-upscale-modes" ? CommandMode::kListKcImageLatentUpscaleModes
                    : action == "samplers" ? CommandMode::kListKcImageSamplers
                    : action == "schedulers" ? CommandMode::kListKcImageSchedulers : CommandMode::kListKcImageUpscalers;
            }
            else
            {
                boost::nowide::cerr << "images generate は --backend text-generation-webui|koboldcpp|vllm、その他の images operation は --backend koboldcpp に対応します。\n";
                return ParseResult::kProgramOptionsError;
            }
            return ParseResult::kSuccess;
        }

        ParseResult ConfigureVideoCommand(Config& cfg, const boost::program_options::variables_map& vm,
            const std::string_view action)
        {
            const auto backend_option{ vm.find("backend") };
            if (backend_option == vm.end() || backend_option->second.as<std::string>() != "vllm"
                || (action != "create" && action != "create-sync" && action != "segment" && action != "depth" && action != "bodies" && action != "stream" && action != "stream-output" && action != "list"
                    && action != "show" && action != "content" && action != "delete"))
            {
                boost::nowide::cerr << "videos <create|create-sync|stream|stream-output|segment|depth|bodies|list|show|content|delete> は --backend vllm が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const bool create_action{ action == "create" || action == "create-sync" };
            const bool video_input_action{ action == "segment" || action == "depth" || action == "bodies" };
            const bool stream_action{ action == "stream" };
            const bool stream_output_action{ action == "stream-output" };
            if (create_action)
            {
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "videos create|create-sync には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!cfg.llm.video_file.empty())
                {
                    boost::nowide::cerr << "videos create|create-sync は --input-video を受け取りません。\n";
                    return ParseResult::kProgramOptionsError;
                }
            }
            else if (video_input_action)
            {
                if (cfg.llm.video_file.empty())
                {
                    boost::nowide::cerr << "videos segment|depth|bodies には --input-video が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
            }
            else if (stream_action)
            {
                if (cfg.vllm_omni_video.stream_events_file.empty())
                {
                    boost::nowide::cerr << "videos stream には --video-stream-events-file が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!cfg.llm.video_file.empty() || !cfg.vllm_omni_video.upload_files.empty())
                {
                    boost::nowide::cerr << "videos stream は --input-video と --video-upload を受け取りません。\n";
                    return ParseResult::kProgramOptionsError;
                }
            }
            else if (stream_output_action)
            {
                if (cfg.llm.api_options.empty())
                {
                    boost::nowide::cerr << "videos stream-output には --request-json が必要です。\n";
                    return ParseResult::kProgramOptionsError;
                }
                if (!cfg.llm.video_file.empty() || !cfg.vllm_omni_video.upload_files.empty())
                {
                    boost::nowide::cerr << "videos stream-output は --input-video と --video-upload を受け取りません。\n";
                    return ParseResult::kProgramOptionsError;
                }
            }
            else if (!cfg.llm.api_options.empty() || !cfg.vllm_omni_video.upload_files.empty() || !cfg.llm.video_file.empty())
            {
                boost::nowide::cerr << "videos list/show/content/delete は request body や video input を受け取りません。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (create_action || stream_action || stream_output_action || (video_input_action && action != "bodies"))
            {
                const ParseResult model_result{ ApplyModelOption(cfg, vm, "videos") };
                if (model_result != ParseResult::kSuccess) return model_result;
            }
            if ((action == "show" || action == "content" || action == "delete")
                && cfg.vllm_omni_video.video_id.empty())
            {
                boost::nowide::cerr << "videos show/content/delete には --video-id が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "content" && cfg.vllm_omni_video.content_variant != "video"
                && cfg.vllm_omni_video.content_variant != "lidar")
            {
                boost::nowide::cerr << "--video-variant は video または lidar です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "vllm";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
            cfg.command_mode = action == "create" ? CommandMode::kCreateVllmOmniVideo
                : action == "create-sync" ? CommandMode::kCreateSyncVllmOmniVideo
                : action == "stream" ? CommandMode::kStreamVllmOmniVideo
                : action == "stream-output" ? CommandMode::kStreamVllmOmniVideoOutput
                : action == "segment" ? CommandMode::kSegmentVllmOmniVideo
                : action == "depth" ? CommandMode::kEstimateVllmOmniVideoDepth
                : action == "bodies" ? CommandMode::kEstimateVllmOmniVideoBodies
                : action == "list" ? CommandMode::kListVllmOmniVideos
                : action == "show" ? CommandMode::kGetVllmOmniVideo
                : action == "content" ? CommandMode::kDownloadVllmOmniVideo : CommandMode::kDeleteVllmOmniVideo;
            return ParseResult::kSuccess;
        }
    }
}
