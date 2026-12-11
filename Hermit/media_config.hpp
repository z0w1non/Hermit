#ifndef HERMIT_MEDIA_CONFIG_HPP
#define HERMIT_MEDIA_CONFIG_HPP

#include <string>
#include <string_view>
#include <vector>

#include "filesystem.hpp"

namespace hermit
{
    struct Config;
    struct ImageInfo
    {
        std::string base64_image;
        std::string mime_type;
        static ImageInfo FromFile(std::string_view path, const Config& cfg);
        static ImageInfo FromFile(std::string_view path, const Config& cfg, const filesystem::FileReader& reader);
    };
    struct SbParameters
    {
        std::string host, port, target, audio_target{ "/tools/get_audio" }, audio_path, text_file, output_file, text, model_name, encoding,
            editor_word_id;
        int model_id{};
        std::string speaker_name;
        int speaker_id{};
        double sdp_ratio{}, noise{}, noisew{}, length{};
        std::string language;
        bool auto_split{};
        double split_interval{};
        std::string assist_text;
        double assist_text_weight{};
        std::string style;
        double style_weight{};
        std::string reference_audio_path;
    };
    struct CuParameters
    {
        std::string host, port, prompt_target, upload_image_target;
        std::string api_action, api_options;
        std::string api_prefix{ "legacy" };
        std::string api_method, api_path, api_body_file, api_content_type, api_prompt_id, api_asset_id, api_asset_hash, api_task_id, api_export_name, api_node_class, api_model_folder, api_model_file, api_model_path_index, api_metadata_folder, api_user_id, api_setting_id, api_subgraph_id, api_websocket_token, userdata_path, userdata_destination, api_template_path, client_id;
        int event_count{};
        int api_websocket_receive_count{};
        std::vector<std::string> api_websocket_messages;
        std::vector<std::string> api_websocket_binary_files;
        std::string prompt, prompt_file, output_directory, upload_file;
        std::vector<std::string> upload_images;
        bool preserve_subdirectories{}, api_raw_response{};
    };
}

#endif
