#include <string>
#include <string_view>
#include <vector>

#include <boost/program_options.hpp>

#include "config.hpp"
#include "command_line_vllm_video_options_internal.hpp"

namespace hermit
{
    namespace command_line
    {
        namespace detail
        {
            void AddVllmVideoOptions(Config& cfg, std::string_view command, std::string_view action,
                std::string_view backend, bool all_options, boost::program_options::options_description& target)
            {
                namespace po = boost::program_options;

                po::options_description video_id_options("vLLM-Omni video ID");
                video_id_options.add_options()
                    ("video-id", po::value(&cfg.vllm_omni_video.video_id)->default_value(""), "vLLM-Omni video job ID");

                po::options_description video_variant_options("vLLM-Omni video content variant");
                video_variant_options.add_options()
                    ("video-variant", po::value(&cfg.vllm_omni_video.content_variant)->default_value("video"), "Video content variant: video or lidar");

                po::options_description video_upload_options("vLLM-Omni video file upload");
                video_upload_options.add_options()
                    ("video-upload", po::value<std::vector<std::string>>()->composing()->notifier([&cfg](const auto& files)
                        { cfg.vllm_omni_video.upload_files.insert(cfg.vllm_omni_video.upload_files.end(), files.begin(), files.end()); }),
                        "Multipart file as field=path; repeat for additional video API upload fields");

                po::options_description video_bodies_file_options("vLLM-Omni video bodies JSON file parts");
                video_bodies_file_options.add_options()
                    ("video-frames-file", po::value(&cfg.vllm_omni_video.frames_file)->default_value(""),
                        "JSON file part for per-frame people and boxes (max 32 MiB)")
                    ("video-intrinsics-file", po::value(&cfg.vllm_omni_video.intrinsics_file)->default_value(""),
                        "JSON file part for camera intrinsics");

                po::options_description video_stream_options("vLLM-Omni streaming video input");
                video_stream_options.add_options()
                    ("video-stream-events-file", po::value(&cfg.vllm_omni_video.stream_events_file)->default_value(""),
                        "JSON array of video.frame, audio.chunk, and video.query events; frame/audio data is Base64");

                po::options_description video_output_controls_options("vLLM-Omni streaming video output controls");
                video_output_controls_options.add_options()
                    ("video-output-controls-file", po::value(&cfg.vllm_omni_video.output_controls_file)->default_value(""),
                        "JSON array of timed session.playback, session.interaction, session.ping, and session.stop events");

                if (all_options)
                {
                    target.add(video_id_options).add(video_variant_options).add(video_upload_options).add(video_bodies_file_options)
                        .add(video_stream_options).add(video_output_controls_options);
                }
                else if (backend == "vllm" && command == "videos")
                {
                    if (action == "show" || action == "content" || action == "delete") target.add(video_id_options);
                    if (action == "content") target.add(video_variant_options);
                    if (action == "create" || action == "create-sync") target.add(video_upload_options);
                    if (action == "bodies") target.add(video_bodies_file_options);
                    if (action == "stream") target.add(video_stream_options);
                    if (action == "stream-output") target.add(video_output_controls_options);
                }
            }
        }
    }
}
