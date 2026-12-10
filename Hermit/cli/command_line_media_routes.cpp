#include <optional>
#include <string>
#include <string_view>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options/variables_map.hpp>
#include <nlohmann/json.hpp>

#include "command_line_media_internal.hpp"
#include "command_line_api_options_internal.hpp"
#include "config.hpp"

namespace hermit::command_line::internal
{
    std::optional<ParseResult> ConfigureMediaCommand(const std::string& command,
        const std::string& action, Config& cfg, const boost::program_options::variables_map& vm)
    {
        if (command == "music")
        {
            const auto backend_option{ vm.find("backend") };
            if (backend_option == vm.end() || backend_option->second.as<std::string>() != "koboldcpp"
                || (action != "prepare" && action != "generate" && action != "transcribe"))
            {
                boost::nowide::cerr << "music <prepare|generate|transcribe> には --backend koboldcpp が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const bool has_invalid_route{ action == "prepare"
                ? cfg.llm.api_path != "/" && cfg.llm.api_path != "/api/extra/music/prepare"
                : action == "generate"
                    ? cfg.llm.api_path != "/" && cfg.llm.api_path != "/api/extra/music/generate"
                    : cfg.llm.api_path != "/" && cfg.llm.api_path != "/api/extra/music/transcribe" };
            const bool has_invalid_body{ !cfg.llm.api_content_type.empty()
                || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty() };
            const bool has_invalid_generate_input{ (cfg.llm.api_options.empty() && cfg.llm.api_body_file.empty())
                || (!cfg.llm.api_options.empty() && !cfg.llm.api_body_file.empty()) || !cfg.llm.audio_file.empty() };
            bool has_native_json_audio{};
            if (action == "transcribe" && !cfg.llm.api_options.empty())
            {
                try
                {
                    const nlohmann::json request = nlohmann::json::parse(cfg.llm.api_options);
                    has_native_json_audio = request.is_object() && request.contains("audio_data")
                        && request.at("audio_data").is_string() && !request.at("audio_data").get_ref<const std::string&>().empty();
                }
                catch (const nlohmann::json::exception&)
                {
                    has_native_json_audio = false;
                }
            }
            const bool has_invalid_action_input{ action == "prepare"
                ? cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.audio_file.empty()
                : action == "generate"
                    ? has_invalid_generate_input
                    : (cfg.llm.audio_file.empty() != has_native_json_audio) || !cfg.llm.api_body_file.empty() };
            if (has_invalid_route || has_invalid_body || has_invalid_action_input)
            {
                boost::nowide::cerr << "music は action に対応する JSON options または audio file が必要で、固定 endpoint 以外を指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "koboldcpp";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "5001" : cfg.backend_connection.port;
            cfg.command_mode = action == "prepare" ? CommandMode::kPrepareKcMusic
                : action == "generate" ? CommandMode::kGenerateKcMusic : CommandMode::kTranscribeKcMusic;
            return ParseResult::kSuccess;
        }
        else if (command == "voices")
        {
            const auto backend_option{ vm.find("backend") };
            if (backend_option == vm.end() || backend_option->second.as<std::string>() != "vllm"
                || (action != "list" && action != "upload" && action != "delete"))
            {
                boost::nowide::cerr << "voices <list|upload|delete> は --backend vllm が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const bool no_voice_fields{ cfg.vllm_omni_voice.name.empty() && cfg.vllm_omni_voice.consent_record_id.empty()
                && cfg.vllm_omni_voice.reference_text.empty() && cfg.vllm_omni_voice.description.empty()
                && !cfg.vllm_omni_voice.replace_existing };
            const bool common_invalid{ !cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty()
                || !cfg.llm.api_content_type.empty() || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty()
                || cfg.llm.api_path != "/" };
            const bool valid_action_input{ action == "list" ? cfg.llm.audio_file.empty() && no_voice_fields
                : action == "upload" ? !cfg.llm.audio_file.empty() && !cfg.vllm_omni_voice.name.empty()
                    && !cfg.vllm_omni_voice.consent_record_id.empty()
                : cfg.llm.audio_file.empty() && !cfg.vllm_omni_voice.name.empty() && cfg.vllm_omni_voice.consent_record_id.empty()
                    && cfg.vllm_omni_voice.reference_text.empty() && cfg.vllm_omni_voice.description.empty()
                    && !cfg.vllm_omni_voice.replace_existing };
            if (common_invalid || !valid_action_input)
            {
                boost::nowide::cerr << "voices list は追加入力なし、upload は --input-audio --voice-name --consent-record-id、delete は --voice-name が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "vllm";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
            cfg.command_mode = action == "list" ? CommandMode::kListVllmOmniVoices
                : action == "upload" ? CommandMode::kUploadVllmOmniVoice : CommandMode::kDeleteVllmOmniVoice;
            return ParseResult::kSuccess;
        }
        else if (command == "audio")
        {
            const auto backend_option{ vm.find("backend") };
            if (action != "generate" || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "vllm")
            {
                boost::nowide::cerr << "audio generate は --backend vllm が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                || !cfg.llm.audio_file.empty() || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty())
            {
                boost::nowide::cerr << "audio generate には --request-json が必要で、raw body と media file は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            const ParseResult model_result{ ApplyModelOption(cfg, vm, "audio") };
            if (model_result != ParseResult::kSuccess) return model_result;
            cfg.llm.backend_name = "vllm";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kGenerateVllmOmniAudio;
            return ParseResult::kSuccess;
        }
        else if (command == "speech")
        {
            const auto backend_option{ vm.find("backend") };
            const std::string backend_name{ backend_option == vm.end()
                ? std::string{} : backend_option->second.as<std::string>() };
            const bool llama_cpp_backend{ backend_name == "llama-cpp" };
            const bool kc_backend{ backend_name == "koboldcpp" };
            const bool tg_backend{ backend_name == "text-generation-webui" };
            const bool vllm_backend{ backend_name == "vllm" };
            const bool ollama_backend{ backend_name == "ollama" };
            if ((action != "create" && action != "batch" && action != "stream" && action != "speakers" && action != "transcribe" && action != "translate" && action != "realtime-transcribe" && action != "duplex")
                || backend_option == vm.end()
                || (action == "create" && !llama_cpp_backend && !kc_backend && !ollama_backend && !vllm_backend)
                || (action == "batch" && !vllm_backend)
                || (action == "stream" && !vllm_backend)
                || (action == "speakers" && !kc_backend)
                || (action == "transcribe" && !llama_cpp_backend && !kc_backend && !tg_backend && !vllm_backend && !ollama_backend)
                || (action == "translate" && !vllm_backend && !ollama_backend)
                || (action == "realtime-transcribe" && !llama_cpp_backend && !vllm_backend)
                || (action == "duplex" && !vllm_backend))
            {
                boost::nowide::cerr << "speech create は --backend llama-cpp|koboldcpp|ollama|vllm、batch|stream|duplex は vllm、speakers は koboldcpp、transcribe は llama-cpp|koboldcpp|vllm|ollama、translate は vllm|ollama、realtime-transcribe は llama-cpp|vllm が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "duplex")
            {
                const auto timeout_option{ vm.find("network-request-timeout") };
                const auto session_id_option{ vm.find("vllm-omni-duplex-session-id") };
                const auto resume_token_option{ vm.find("vllm-omni-duplex-resume-token") };
                const auto last_event_sequence_option{ vm.find("vllm-omni-duplex-last-server-event-seq") };
                const bool has_resume_option{ session_id_option != vm.end() || resume_token_option != vm.end()
                    || last_event_sequence_option != vm.end() };
                const bool resume_mode{ session_id_option != vm.end() && resume_token_option != vm.end()
                    && last_event_sequence_option != vm.end() };
                bool valid_session_config{};
                if (!cfg.llm.api_options.empty())
                {
                    try
                    {
                        valid_session_config = nlohmann::json::parse(cfg.llm.api_options).is_object();
                    }
                    catch (const nlohmann::json::parse_error&)
                    {
                    }
                }
                bool valid_events{ resume_mode || !cfg.llm.api_websocket_messages.empty() };
                for (const std::string& message : cfg.llm.api_websocket_messages)
                {
                    try
                    {
                        const nlohmann::json event = nlohmann::json::parse(message);
                        valid_events = valid_events && event.is_object() && event.contains("type")
                            && event.at("type").is_string() && !event.at("type").get_ref<const std::string&>().empty();
                    }
                    catch (const nlohmann::json::parse_error&)
                    {
                        valid_events = false;
                    }
                }
                const bool valid_new_session{ !resume_mode && !has_resume_option && !cfg.llm.model.empty()
                    && !cfg.llm.api_options.empty() && valid_session_config && !cfg.llm.api_websocket_messages.empty() };
                const bool valid_resume_session{ resume_mode && cfg.llm.model.empty() && cfg.llm.api_options.empty()
                    && cfg.llm.api_websocket_messages.empty() && !cfg.vllm_omni_duplex.resume_session_id.empty()
                    && !cfg.vllm_omni_duplex.resume_token.empty() };
                if ((!valid_new_session && !valid_resume_session) || !valid_events
                    || !cfg.llm.api_websocket_binary_files.empty() || cfg.vllm_omni_duplex.response_count <= 0
                    || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                    || !cfg.llm.audio_file.empty() || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty())
                {
                    boost::nowide::cerr << "speech duplex は新規 session の --model、object の --request-json、1つ以上の --websocket-send、または再接続の --vllm-omni-duplex-session-id、--vllm-omni-duplex-resume-token、--vllm-omni-duplex-last-server-event-seq が必要です。binary/media/body-file input は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.vllm_omni_duplex.resume_mode = resume_mode;
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                if (timeout_option != vm.end() && timeout_option->second.defaulted()) cfg.timeout_request = 600;
                cfg.command_mode = CommandMode::kCreateVllmOmniDuplexSession;
            }
            if (action == "stream")
            {
                const auto prompt_file_option{ vm.find("prompt-file") };
                const bool prompt_file_supplied{ prompt_file_option != vm.end() && !prompt_file_option->second.defaulted() };
                if ((cfg.llm.prompt.empty() && !prompt_file_supplied) || (!cfg.llm.prompt.empty() && prompt_file_supplied)
                    || cfg.llm.api_path != "/"
                    || cfg.llm.api_method != "GET" || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                    || !cfg.llm.audio_file.empty() || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty())
                {
                    boost::nowide::cerr << "speech stream には --prompt または明示的な --prompt-file が必要です。request body、media file、HTTP route/method override は指定できません。\n";
                    return ParseResult::kProgramOptionsError;
                }
                cfg.llm.backend_name = "vllm";
                cfg.backend_connection.port = vm.at("backend-port").defaulted() ? "8000" : cfg.backend_connection.port;
                cfg.command_mode = CommandMode::kCreateVllmOmniSpeechStream;
            }
            if (action == "create" && cfg.llm.api_options.empty() && cfg.llm.api_body_file.empty())
            {
                boost::nowide::cerr << "speech create には --request-json または llama.cpp native /tts 用の --request-body-file が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "batch" && (!vllm_backend || cfg.llm.api_options.empty()
                || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                || cfg.llm.api_path != "/" || !cfg.llm.audio_file.empty()
                || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty()))
            {
                boost::nowide::cerr << "speech batch は vLLM の --request-json を使い、media/body/path override は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "create" && cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/audio/speech"
                && (cfg.llm.api_path != "/audio/speech" || (!llama_cpp_backend && !kc_backend))
                && (cfg.llm.api_path != "/tts" || !llama_cpp_backend)
                && (cfg.llm.api_path != "/api/extra/tts" || !kc_backend)
                && (cfg.llm.api_path != "/tts_to_audio" || !kc_backend))
            {
                boost::nowide::cerr << "speech create の --http-path は backend が対応する speech endpoint でなければなりません。\n";
                return ParseResult::kProgramOptionsError;
            }
            const auto api_key_option{ vm.find("api-key") };
            if (action == "create" && kc_backend && cfg.llm.api_path == "/tts_to_audio"
                && api_key_option != vm.end() && !api_key_option->second.defaulted())
            {
                boost::nowide::cerr << "KoboldCpp XTTS /tts_to_audio は API password を使いません。reverse proxy 認証には --http-headers を指定してください。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "create" && vllm_backend && (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()))
            {
                boost::nowide::cerr << "vLLM speech create は --request-json を使用し、--http-path は /v1/audio/speech 固定です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "create" && llama_cpp_backend && !cfg.llm.api_body_file.empty() && !cfg.llm.model.empty())
            {
                boost::nowide::cerr << "llama.cpp speech create の --model は JSON request body に適用され、--request-body-file と併用できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "create" && ((!cfg.llm.api_options.empty() && !cfg.llm.api_body_file.empty())
                || (!cfg.llm.api_body_file.empty() && (cfg.llm.api_path != "/tts" || cfg.llm.api_content_type.empty()))
                || (kc_backend && (!cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()))
                || (ollama_backend && (!cfg.llm.api_body_file.empty() || cfg.llm.api_path == "/tts"))
                || (!cfg.llm.api_content_type.empty() && cfg.llm.api_body_file.empty())))
            {
                boost::nowide::cerr << "speech create は JSON options または /tts multipart body のどちらか一方を指定してください。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "transcribe" && llama_cpp_backend
                && (cfg.llm.api_body_file.empty() || cfg.llm.api_content_type.empty()))
            {
                boost::nowide::cerr << "speech transcribe には --request-body-file と --request-content-type が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "transcribe" && llama_cpp_backend && cfg.llm.api_path != "/"
                && cfg.llm.api_path != "/v1/audio/transcriptions" && cfg.llm.api_path != "/audio/transcriptions")
            {
                boost::nowide::cerr << "speech transcribe の --http-path は /v1/audio/transcriptions または /audio/transcriptions です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const auto http_path_option{ vm.find("http-path") };
            if (action == "transcribe" && (tg_backend || vllm_backend || ollama_backend)
                && http_path_option != vm.end() && !http_path_option->second.defaulted())
            {
                boost::nowide::cerr << "この backend の speech transcribe は固定 route を使うため --http-path を指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (vllm_backend && (action == "transcribe" || action == "translate"))
            {
                const std::string_view expected_path{ action == "translate"
                    ? "/v1/audio/translations" : "/v1/audio/transcriptions" };
                if (cfg.llm.audio_file.empty() || cfg.llm.model.empty()
                    || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                {
                    boost::nowide::cerr << "vLLM speech transcribe|translate には --input-audio と --model が必要です。multipart body と route は command が選択します。\n";
                    return ParseResult::kProgramOptionsError;
                }
            }
            if (tg_backend && action == "transcribe"
                && (cfg.llm.audio_file.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()))
            {
                boost::nowide::cerr << "Text Generation Web UI speech transcribe には --input-audio が必要です。multipart body と route は command が選択します。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (kc_backend && action == "transcribe")
            {
                const bool openai_compatible{ cfg.llm.api_path == "/v1/audio/transcriptions"
                    || cfg.llm.api_path == "/audio/transcriptions" };
                bool has_native_json_audio{};
                bool contains_json_audio{};
                if (!cfg.llm.api_options.empty())
                {
                    try
                    {
                        const nlohmann::json request = nlohmann::json::parse(cfg.llm.api_options);
                        contains_json_audio = request.is_object() && request.contains("audio_data");
                        has_native_json_audio = contains_json_audio && request.at("audio_data").is_string()
                            && !request.at("audio_data").get_ref<const std::string&>().empty();
                    }
                    catch (const nlohmann::json::exception&)
                    {
                        has_native_json_audio = false;
                    }
                }
                const bool input_valid{ cfg.llm.audio_file.empty() ? has_native_json_audio
                    : !contains_json_audio };
                if (!input_valid || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                    || (cfg.llm.api_path != "/" && cfg.llm.api_path != "/api/extra/transcribe"
                        && cfg.llm.api_path != "/v1/audio/transcriptions" && cfg.llm.api_path != "/audio/transcriptions")
                    || (openai_compatible && cfg.llm.audio_file.empty()))
                {
                    boost::nowide::cerr << "KoboldCpp speech transcribe は native endpoint では --input-audio または --request-json の audio_data の一方を指定し、OpenAI 互換 endpoint では --input-audio を指定してください。\n";
                    return ParseResult::kProgramOptionsError;
                }
            }
            if (ollama_backend && (action == "transcribe" || action == "translate"))
            {
                if (cfg.llm.audio_file.empty() || cfg.llm.model.empty()
                    || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty())
                {
                    boost::nowide::cerr << "Ollama speech transcribe|translate には --input-audio と --model が必要です。multipart body と route は command が選択します。\n";
                    return ParseResult::kProgramOptionsError;
                }
            }
            if (action == "realtime-transcribe" && (cfg.llm.audio_file.empty()
                || (llama_cpp_backend && (cfg.llama_cpp.realtime_sample_rate < 8000
                    || cfg.llama_cpp.realtime_sample_rate > 192000))
                || (vllm_backend && ((cfg.llama_cpp.realtime_sample_rate != 0
                    && cfg.llama_cpp.realtime_sample_rate != 16000) || cfg.llm.model.empty()))
                || !cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                || !cfg.llm.video_file.empty() || !cfg.llm.image_file.empty()
                || (cfg.llm.api_path != "/" && cfg.llm.api_path != "/v1/realtime")))
            {
                boost::nowide::cerr << "speech realtime-transcribe には PCM16 mono の --input-audio が必要です。llama-cpp は 8000〜192000 Hz、vllm はモデル名必須で 16000 Hz 固定です。HTTP body/options、image/video file は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (action == "speakers" && (!cfg.llm.api_options.empty() || !cfg.llm.api_body_file.empty()
                || !cfg.llm.api_content_type.empty() || !cfg.llm.audio_file.empty() || !cfg.llm.image_file.empty()
                || !cfg.llm.video_file.empty() || (cfg.llm.api_path != "/"
                    && cfg.llm.api_path != "/api/extra/speakers_list"
                    && cfg.llm.api_path != "/v1/audio/voices" && cfg.llm.api_path != "/audio/voices"
                    && cfg.llm.api_path != "/speakers_list" && cfg.llm.api_path != "/speakers")))
            {
                boost::nowide::cerr << "speech speakers は KoboldCpp または vLLM-Omni の voice-list endpoint のみを使い、request body は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = backend_name;
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? tg_backend ? "5000" : kc_backend ? "5001" : vllm_backend ? "8000" : ollama_backend ? "11434" : "9931" : cfg.backend_connection.port;
            cfg.command_mode = action == "duplex" ? CommandMode::kCreateVllmOmniDuplexSession
                : action == "batch" ? CommandMode::kCreateVllmOmniSpeechBatch
                : action == "stream" ? CommandMode::kCreateVllmOmniSpeechStream
                : action == "speakers" ? CommandMode::kListKcSpeakers
                : action == "create" && vllm_backend ? CommandMode::kCreateVllmOmniSpeech
                : action == "create" && ollama_backend ? CommandMode::kCreateOllamaSpeech
                : action == "create" && kc_backend ? CommandMode::kCreateKcTts
                : action == "create" ? CommandMode::kCreateLlamaCppSpeech
                : action == "transcribe" && llama_cpp_backend ? CommandMode::kCreateLlamaCppTranscription
                : action == "transcribe" && tg_backend ? CommandMode::kTranscribeTgAudio
                : action == "transcribe" && kc_backend ? CommandMode::kTranscribeKcAudio
                : action == "transcribe" && ollama_backend ? CommandMode::kTranscribeOllamaAudio
                : action == "transcribe" ? CommandMode::kTranscribeVllmAudio
                : action == "translate" && ollama_backend ? CommandMode::kTranslateOllamaAudio
                : action == "translate" ? CommandMode::kTranslateVllmAudio
                : vllm_backend ? CommandMode::kTranscribeVllmRealtime : CommandMode::kTranscribeLlamaCppRealtime;
            return ParseResult::kSuccess;
        }
        return std::nullopt;
    }
}