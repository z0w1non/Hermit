#ifndef HERMIT_LLM_CONFIG_HPP
#define HERMIT_LLM_CONFIG_HPP

#include <cstdint>
#include <string>
#include <vector>

#include "llm_types.hpp"

namespace hermit
{
    struct LlmParameters
    {
        std::string prompt, prompt_file, output_file, chat_file;
        std::string generation_prefix, generation_suffix, paragraphs_file, image_file, image_mask_file;
        std::vector<std::string> image_files;
        std::string audio_file, video_file;
        std::string host, port, api_key, admin_api_key, model, backend_name;
        std::string completions_target, token_count_target, chat_completions_target, models_target, embedding_target;
        std::string tokenize_target, detokenize_target, tokenize_options;
        std::string json_to_grammar_options;
        std::string kc_generation_action;
        std::string running_models_target, model_info_target, model_info_options;
        std::string model_action, model_action_target, model_action_options;
        std::string server_pause_mode{ "abort" };
        std::string server_checkpoint_mode{ "wait" };
        std::string server_sleep_mode{ "abort" };
        int server_sleep_level{ 1 };
        bool server_sleep_reset_connector{ true };
        bool server_reset_running_requests{};
        bool server_reset_external_cache{};
        std::string server_profile_options;
        std::string server_elastic_ep_options;
        std::string server_weight_transfer_options;
        std::string server_collective_rpc_options;
        std::string server_weight_checker_options;
        std::string llama_cpp_slot_cache_file;
        int llama_cpp_slot_id{ -1 };
        std::string llama_cpp_conversation_id;
        std::uint64_t llama_cpp_stream_offset{};
        int llama_cpp_realtime_sample_rate{};
        bool server_world_size_include_dp{ true };
        std::vector<std::string> server_wake_up_tags;
        std::vector<std::string> server_abort_request_ids;
        std::string api_method, api_path, api_options, api_body_file, api_content_type, api_headers;
        std::vector<std::string> api_websocket_messages;
        int api_websocket_receive_count{};
        std::vector<std::string> embedding_inputs;
        std::string embedding_options;
        std::string ollama_usage_range{ "7d" };
        std::string ollama_usage_scope{ "self" };
        std::string ollama_usage_group_by;
        std::string ollama_web_target{ "hosted" };
        std::string ollama_web_query, ollama_web_url;
        std::string ollama_blob_digest;
        int ollama_web_max_results{ 5 };
        std::vector<int> token_ids;
        int min_completion_tokens{};
        int max_completion_iterations{};
        std::string reasoning_prefix, reasoning_suffix;
        bool code_block_extract{};
        LlmBackendParameters* backend{};
        LlmMode mode;
    };
}

#endif
