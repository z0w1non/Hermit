#ifndef HERMIT_LLM_CONFIG_HPP
#define HERMIT_LLM_CONFIG_HPP

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "llm_types.hpp"

namespace hermit
{
    struct OllamaParameters
    {
        std::string usage_range{ "7d" };
        std::string usage_scope{ "self" };
        std::string usage_group_by;
        std::string account_encoded_key;
        std::string web_target{ "hosted" };
        std::string web_url;
        std::string kc_web_query;
        std::string blob_digest;
        int web_max_results{ 5 };
        std::string running_models_target, model_info_target, model_info_options, model_action_target;
    };

    struct VllmServerParameters
    {
        std::optional<double> health_timeout_s;
        std::string pause_mode{ "abort" };
        bool pause_clear_cache{ true };
        std::string server_info_format{ "json" };
        std::string checkpoint_mode{ "wait" };
        std::string sleep_mode{ "abort" };
        int sleep_level{ 1 };
        bool sleep_reset_connector{ true };
        bool reset_running_requests{};
        bool reset_external_cache{};
        std::string profile_options;
        std::string elastic_ep_options;
        std::string weight_transfer_options;
        std::string collective_rpc_options;
        std::string weight_checker_options;
        bool world_size_include_dp{ true };
        std::vector<std::string> wake_up_tags;
        std::vector<std::string> abort_request_ids;
    };

    struct VllmOmniVoiceParameters
    {
        std::string name, consent_record_id, reference_text, description;
    };

    struct VllmOmniVideoParameters
    {
        std::string video_id;
        std::string content_variant{ "video" };
        std::string frames_file;
        std::string stream_events_file;
        std::string output_controls_file;
        std::string intrinsics_file;
        std::vector<std::string> upload_files;
    };

    struct VllmOmniDuplexParameters
    {
        int response_count{ 1 };
        std::string resume_session_id;
        std::string resume_token;
        std::uint64_t last_received_server_event_seq{};
        bool resume_mode{};
    };

    struct LlamaCppParameters
    {
        std::string slot_cache_file;
        int slot_id{ -1 };
        bool fail_on_no_slot{};
        std::string conversation_id;
        std::uint64_t stream_offset{};
        int realtime_sample_rate{};
    };

    struct LlmParameters
    {
        std::string prompt, prompt_file, output_file, chat_file;
        std::string generation_prefix, generation_suffix, image_file, image_mask_file;
        std::string web_query;
        std::vector<std::string> image_files;
        std::string audio_file, video_file;
        std::string model, backend_name;
        std::string completions_target, token_count_target, chat_completions_target, models_target, embedding_target;
        std::string tokenize_target, detokenize_target, tokenize_options;
        std::string model_action, model_action_options;
        std::string api_method, api_path, api_options, api_body_file, api_content_type;
        std::string api_json_file, api_merge_patch, api_json_inspect;
        std::vector<std::string> api_json_sets;
        std::vector<std::string> api_websocket_messages;
        std::vector<std::string> api_websocket_binary_files;
        int api_websocket_receive_count{};
        std::vector<std::string> embedding_inputs;
        std::string embedding_token_ids;
        std::string embedding_options;
        std::vector<int> token_ids;
        int min_completion_tokens{};
        int max_completion_iterations{};
        std::string strip_section_start, strip_section_end;
        LlmBackendParameters* backend{};
        LlmMode mode;
    };
}

#endif
