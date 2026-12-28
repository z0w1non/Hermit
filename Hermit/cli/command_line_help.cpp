#include <boost/nowide/iostream.hpp>
#include <boost/program_options.hpp>

#include "command_line.hpp"
#include "config.hpp"
#include "text_backend_catalog.hpp"
#include "command_line_help_internal.hpp"

namespace hermit
{
    namespace command_line
    {
        namespace detail
        {
            static void PrintGenerationOptionSupport()
            {
                constexpr const char* names[]{ "max-tokens", "temperature", "top-p", "seed", "stop-sequence",
                    "presence-penalty", "frequency-penalty" };
                Config scratch;
                auto& output{ boost::nowide::cout };
                output << "テキスト生成の共通オプション対応（mode による制約は個別 help を参照）:\n";
                for (const auto& backend : kTextBackends)
                {
                    const auto options{ MakeOptionsDescription(scratch, "generate", {}, backend.name) };
                    output << "  " << backend.name << ":";
                    for (const char* name : names)
                        if (options.find_nothrow(name, false)) output << " --" << name;
                    output << '\n';
                }
            }

            void PrintScopedCommandLineHelp(const boost::program_options::options_description& options, bool generation,
                std::string_view backend)
            {
                auto& output{ boost::nowide::cout };
                output << "選択した操作で使えるオプション:\n";
                if (generation)
                {
                    output << "基本例:\n";
                    if (const auto* selected{ FindTextBackend(backend) })
                        output << "  hermit.exe generate --backend " << selected->name << " --model <model-id> --prompt \"Hello\"\n";
                    else if (backend == "stable-diffusion-webui")
                        output << "  hermit.exe generate --backend stable-diffusion-webui --stable-diffusion-webui-prompt <text> --stable-diffusion-webui-negative-prompt <text>\n";
                    else if (backend == "style-bert-vits2")
                        output << "  hermit.exe generate --backend style-bert-vits2 --style-bert-vits2-text <text>\n";
                    else if (backend == "comfyui")
                        output << "  hermit.exe generate --backend comfyui --comfyui-prompt-file <workflow.json>\n";
                    else output << "  hermit.exe generate --backend <backend> [options]\n";
                    output << "共通オプションは選択した backend で利用可能なものを表示します。\n";
                    for (const char* name : { "max-tokens", "temperature", "top-p", "seed", "stop-sequence",
                        "presence-penalty", "frequency-penalty" })
                    {
                        if (options.find_nothrow(name, false)) output << "  --" << name << '\n';
                    }
                    PrintGenerationOptionSupport();
                }
                output << '\n' << options << '\n';
                output << "全体のコマンド例は --help で確認できます。\n";
            }

            void PrintCommandLineHelp(const boost::program_options::options_description& options_description)
            {
                boost::nowide::cout
                    << "基本例:\n"
                    << "  hermit.exe models list --backend ollama\n"
                    << "  hermit.exe generate --backend ollama --model <model-id> --prompt \"Hello\"\n"
                    << "  hermit.exe generate --backend ollama --model <model-id> --prompt \"Hello\" --output-file answer.txt\n"
                    << "  hermit.exe generate --backend llama-cpp --model <model-id> --prompt \"Hello\"\n\n"
                    << "使い方:\n"
                    << "  Hermit generate --backend <text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama|stable-diffusion-webui|style-bert-vits2|comfyui> [--seed <n>] [options]\n"
                    << "  Hermit server shutdown --backend koboldcpp [options]\n"
                    << "  Hermit server slots --backend llama-cpp [--llama-cpp-fail-on-no-slot] [options]\n"
                    << "  hermit server storage-settings-get --backend llama-cpp [options]\n"
                    << "  hermit server storage-settings-set --backend llama-cpp --request-json <object> [options]\n"
                    << "  hermit server task-output --backend llama-cpp --request-json <object> [options]\n"
                    << "  hermit server task-stop --backend llama-cpp --request-json <object> [options]\n"
                    << "  hermit server task-create --backend llama-cpp --request-json <object> [options]\n"
                    << "  hermit server tools-list --backend llama-cpp [options]\n"
                    << "  hermit server tools-call --backend llama-cpp --request-json <object> [options]\n"
                    << "  hermit server task-events --backend llama-cpp --request-json <object> [options]\n"
                    << "  Hermit slot-cache <save|restore|erase> --backend llama-cpp --llama-cpp-slot-id <id> [--llama-cpp-slot-cache-file <name>] [options]\n"
                    << "  Hermit server metrics --backend llama-cpp [--model <model-id>] [options]\n"
                    << "  Hermit server properties --backend llama-cpp [--model <model-id>] [options]\n"
                    << "  Hermit server properties --backend koboldcpp [options]\n"
                    << "  Hermit models list --backend <lm-studio|llama-cpp|vllm|ollama|text-generation-webui|koboldcpp> [options]\n"
                    << "  Hermit models <load|unload> --backend llama-cpp --model <model> [options]\n"
                    << "  Hermit models download --backend llama-cpp --model-action-json <json> [options]\n"
                    << "  Hermit models delete --backend llama-cpp --model <model> [--model-action-json <json>] [options]\n"
                    << "  Hermit models openai-list --backend <text-generation-webui|koboldcpp|lm-studio|ollama> [options]\n"
                    << "  Hermit models openai-show --backend <text-generation-webui|ollama> --model <model> [options]\n"
                    << "  Hermit models show --backend <lm-studio|ollama|koboldcpp> --model <model> [options]\n"
                    << "  Hermit models running --backend <ollama|koboldcpp> [options]\n"
                    << "  Hermit models version --backend ollama [options]\n"
                    << "  Hermit models ollama-version --backend koboldcpp [options]\n"
                    << "  Hermit models admin-list --backend koboldcpp --api-key <admin-password> [options]\n"
                    << "  Hermit admin-state <check|clear> --backend koboldcpp --api-key <admin-password> [options]\n"
                    << "  Hermit admin-state <save|load> --backend koboldcpp --api-key <admin-password> --request-json '{\"slot\":0}' [options]\n"
                    << "  Hermit shared-story get --backend koboldcpp [options]\n"
                    << "  Hermit shared-story status --backend koboldcpp [--request-json <JSON>] [options]\n"
                    << "  Hermit shared-story set --backend koboldcpp --request-json <JSON> [options]\n"
                    << "  Hermit server-saves list --backend koboldcpp [options]\n"
                    << "  Hermit server-saves <load|save> --backend koboldcpp --request-json <JSON> [options]\n"
                    << "  Hermit models recommendations --backend ollama [options]\n"
                    << "  Hermit usage show --backend text-generation-webui [--text-generation-webui-usage-start-date <YYYY-MM-DD>] [--text-generation-webui-usage-end-date <YYYY-MM-DD>] [options]\n"
                    << "  Hermit usage show --backend ollama [--ollama-usage-range <24h|7d|30d>] [--ollama-usage-scope <self|team>] [--ollama-usage-group-by model] [options]\n"
                    << "  Hermit balance show --backend ollama [options]\n"
                    << "  Hermit cloud status --backend ollama [options]\n"
                    << "  Hermit account <show|signout|disconnect> --backend ollama [options]\n"
                    << "  Hermit blobs <exists|create> --backend ollama --ollama-blob-digest sha256:<64-lowercase-hex> [--request-body-file <file>] [options]\n"
                    << "  Hermit web search --backend ollama --query <query> [--ollama-web-target <hosted|local>] [--ollama-web-max-results <1-10>] [options]\n"
                    << "  Hermit web search --backend koboldcpp --query <query> [options]\n"
                    << "  Hermit web fetch --backend ollama --ollama-web-url <url> [--ollama-web-target <hosted|local>] [options]\n"
                    << "  Hermit models <load|unload|download|download-status> --backend lm-studio --model-action-json <json> [options]\n"
                    << "  Hermit responses create --backend <koboldcpp|lm-studio|llama-cpp|vllm|ollama> --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [options]\n"
                    << "  Hermit responses compact --backend ollama --request-json <json> [options]\n"
                    << "  Hermit responses <get|cancel> --backend vllm --request-json <json> [options]\n"
                    << "  Hermit responses count-tokens --backend llama-cpp --request-json <json> [options]\n"
                    << "  Hermit completions create --backend <text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama> --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--seed <n>] [--stop-sequence <text>...] [--http-path <route>] [options]\n"
                    << "  Hermit chat-completions create --backend <text-generation-webui|koboldcpp|lm-studio|llama-cpp|vllm|ollama> --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--seed <n>] [--stop-sequence <text>...] [--http-path <route>] [options]\n"
                    << "  Hermit chat-completions count-tokens --backend llama-cpp --request-json <json> [options]\n"
                    << "  Hermit native-chat create --backend lm-studio --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [options]\n"
                    << "  Hermit native-chat create --backend ollama --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--stop-sequence <text>...] [options]\n"
                    << "  Hermit native-generate create --backend ollama --request-json <json> [--model <id>] [--max-tokens <n>] [--temperature <value>] [--top-p <value>] [--stop-sequence <text>...] [options]\n"

                    << "  Hermit decisions create --backend <lm-studio|vllm> --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit messages create --backend <text-generation-webui|koboldcpp|lm-studio|vllm|llama-cpp|ollama> --request-json <json> [--model <id>] [--max-tokens <n>] [--stop-sequence <text>...] [options]\n"
                    << "  Hermit messages count-tokens --backend <vllm|llama-cpp> --request-json <json> [options]\n"
                    << "  Hermit systemone create --backend <lm-studio|ollama|vllm> --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit completion create --backend llama-cpp --request-json <json> [--http-path </completion|/completions>] [options]\n"
                    << "  Hermit infill complete --backend llama-cpp --request-json <json> [options]\n"
                    << "  Hermit speech create --backend llama-cpp --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit speech create --backend llama-cpp [--http-path /tts] --request-body-file <multipart-body> --request-content-type <type> [options]\n"
                    << "  Hermit speech create --backend ollama|vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit audio generate --backend vllm --request-json <json> [--model <id>] [--output-file <path>] [options]\n"
                    << "  Hermit speech batch --backend vllm --request-json <json> [--model <id>] [--output-file <path>] [options]\n"
                    << "  Hermit speech create --backend koboldcpp --request-json <json> [options]\n"
                    << "  Hermit speech stream --backend vllm (--prompt <text>|--prompt-file <file>) [--model <id>] [options]\n"
                    << "  Hermit speech speakers --backend koboldcpp [options]\n"
                    << "  Hermit voices list --backend vllm [options]\n"
                    << "  Hermit voices upload --backend vllm --input-audio <file> --voice-name <name> --consent-record-id <id> [--voice-reference-text <text>] [--voice-description <text>] [options]\n"
                    << "  Hermit voices delete --backend vllm --voice-name <name> [options]\n"
                    << "  Hermit music prepare --backend koboldcpp --request-json <json> [options]\n"
                    << "  Hermit music generate --backend koboldcpp (--request-json <json>|--request-body-file <plan.json>) [options]\n"
                    << "  Hermit music transcribe --backend koboldcpp [--input-audio <audio-file>] [--request-json <json>] [options]\n"
                    << "  Hermit speech transcribe --backend koboldcpp [--input-audio <wav|mp3|flac>] [--request-json <json>] [options]\n"
                    << "  Hermit speech transcribe --backend llama-cpp --request-body-file <multipart-body> --request-content-type <multipart-content-type> [options]\n"
                    << "  Hermit speech transcribe --backend text-generation-webui --input-audio <audio-file> [--model <whisper-model>] [--request-json <json>] [options]\n"
                    << "  Hermit speech transcribe --backend vllm --input-audio <audio-file> --model <model> [--request-json <json>] [options]\n"
                    << "  Hermit speech translate --backend vllm --input-audio <audio-file> --model <model> [--request-json <json>] [options]\n"
                    << "  Hermit speech transcribe|translate --backend ollama --input-audio <audio-file> --model <model> [--request-json <json>] [options]\n"
                    << "  Hermit speech realtime-transcribe --backend llama-cpp --input-audio <pcm16-mono> [--llama-cpp-realtime-sample-rate <rate>] [options]\n"
                    << "  Hermit speech realtime-transcribe --backend vllm --input-audio <pcm16-mono> --model <id> [options]\n"
                    << "  Hermit speech duplex --backend vllm --model <id> --request-json <session-config> --websocket-send <JSON event>... [options]\n"
                    << "  Hermit robot-policy session --backend vllm --request-json <session-script> [options]\n"
                    << "  Hermit chat-control reasoning-end --backend llama-cpp --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit stream-session <resume|lookup|cancel> --backend llama-cpp [options]\n"
                    << "  Hermit apply-template create --backend llama-cpp --request-json <json> [options]\n"
                    << "  Hermit vertex-ai predict --backend llama-cpp --request-json <json> [--http-path /predict] [options]\n"
                    << "  Hermit batch-chat create --backend vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit rerank create --backend <vllm|llama-cpp> --request-json <json> [--model <id>] [--http-path <path>] [options]\n"
                    << "  Hermit pooling create --backend vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit classify create --backend vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit score create --backend vllm --request-json <json> [--model <id>] [--http-path /score|/v1/score] [options]\n"
                    << "  Hermit generative-score create --backend vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit token-generation create --backend vllm --request-json <json> [options]\n"
                    << "  Hermit render create --backend vllm --http-path </v1/completions/render|/v1/chat/completions/render|/v1/messages/render|/v1/responses/render|/cohere/v2/chat/render> --request-json <json> [options]\n"
                    << "  Hermit derender create --backend vllm --http-path </v1/completions/derender|/v1/chat/completions/derender> --request-json <json> [options]\n"
                    << "  Hermit cohere-embed create --backend vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit cohere-chat create --backend vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit cohere-chat stream --backend vllm --request-json <json> [--model <id>] [options]\n"
                    << "  Hermit moderations create --backend text-generation-webui --request-json <json> [options]\n"
                    << "  Hermit images generate --backend <text-generation-webui|koboldcpp|vllm> --request-json <json> [options]\n"
                << "  Hermit images edit --backend koboldcpp --input-image <file> --request-json <json> [--input-images <files...>] [--input-mask <file>] [--output-file <file>] [options]\n"
                    << "  Hermit images edit --backend vllm --request-json <json> [--input-image <file>] [--input-images <files...>] [--input-mask <file>] [--output-file <file>] [options]\n"
                << "  Hermit images segment --backend vllm --input-image <file> [--request-json <json>] [options]\n"
                    << "  Hermit videos create --backend vllm --request-json <json> [--video-upload <field=path> ...] [options]\n"
                    << "  Hermit videos create-sync --backend vllm --request-json <json> --output-file <file> [--video-upload <field=path> ...] [options]\n"
                    << "  Hermit videos stream --backend vllm --video-stream-events-file <json> [--request-json <session-config>] [--model <id>] [options]\n"
                    << "  Hermit videos stream-output --backend vllm --request-json <session-start> --output-file <file> [--model <id>] [options]\n"
                    << "  Hermit videos segment --backend vllm --input-video <file> [--request-json <json>] [--model <id>] [options]\n"
                    << "  Hermit videos depth --backend vllm --input-video <file> [--request-json <json>] [--model <id>] [--output-file <base>] [options]\n"
                    << "  Hermit videos bodies --backend vllm --input-video <file> [--request-json <json>] [--video-frames-file <json>] [--video-intrinsics-file <json>] [--model <id>] [--output-file <base>] [options]\n"
                    << "  Hermit videos list --backend vllm [options]\n"
                    << "  Hermit videos show --backend vllm --video-id <id> [options]\n"
                    << "  Hermit videos content --backend vllm --video-id <id> [--video-variant <video|lidar>] --output-file <file> [options]\n"
                    << "  Hermit videos delete --backend vllm --video-id <id> [options]\n"
                    << "  Hermit images interrogate --backend koboldcpp --input-image <file> [--request-json <json>] [options]\n"
                    << "  Hermit images progress --backend koboldcpp [--request-json <json>] [options]\n"
                    << "  Hermit images cached-result --backend koboldcpp --request-json <json> [options]\n"
                    << "  Hermit images samplers --backend koboldcpp [options]\n"
                    << "  Hermit images models --backend koboldcpp [options]\n"
                    << "  Hermit images options --backend koboldcpp [options]\n"
                    << "  Hermit images latent-upscale-modes --backend koboldcpp [options]\n"
                    << "  Hermit images schedulers --backend koboldcpp [options]\n"
                    << "  Hermit images upscalers --backend koboldcpp [options]\n"
                    << "  Hermit images upscale --backend koboldcpp --input-image <file> [--request-json <json>] [--output-file <file>] [options]\n"
                    << "  Hermit images upscale-batch --backend koboldcpp [--input-image <file>] --input-images <files...> [--request-json <json>] [--output-file <prefix>] [options]\n"
                    << "  Hermit health check --backend text-generation-webui [options]\n"
                    << "  Hermit health check --backend llama-cpp [options]\n"
                    << "  Hermit health check --backend ollama [options]\n"
                    << "  Hermit health check --backend koboldcpp [options]\n"
                    << "  Hermit health <check|ready> --backend vllm [--vllm-server-health-timeout-seconds <seconds>] [options]\n"
                    << "  Hermit server <version|load|metrics|tokenizer-info|info|ping|invocations|scale-elastic-ep|is-scaling-elastic-ep|fault-tolerance-apply|fault-tolerance-status|pause|resume|is-paused|weight-info|world-size|is-sleeping|sleep|wake-up|omni-sleep|omni-wake-up|release-kv-cache|reset-prefix-cache|reset-mm-cache|reset-encoder-cache|checkpoint-prepare|checkpoint-status|checkpoint-restore|start-profile|stop-profile|init-weight-transfer|start-weight-update|update-weights|finish-weight-update|set-weight-version|shutdown-weight-transfer|abort-requests|abort-token-requests|collective-rpc> --backend vllm [options]\n"
                    << "  Hermit generation stop --backend text-generation-webui [options]\n"
                    << "  Hermit generation stream --backend koboldcpp --request-json <json> [options]\n"
                    << "  Hermit generation <check|abort|logprobs> --backend koboldcpp [--request-json '{\"genkey\":\"...\"}'] [options]\n"
                    << "  Hermit logits get --backend text-generation-webui --request-json <json> [options]\n"
                    << "  Hermit chat-prompt create --backend text-generation-webui --request-json <json> [options]\n"
                    << "  Hermit loras list --backend text-generation-webui [options]\n"
                    << "  Hermit loras <load|unload> --backend text-generation-webui [--model-action-json <json>] [options]\n"
                    << "  Hermit loras <list|load|unload|sagemaker-load|sagemaker-unload> --backend vllm [--model-action-json <json>] [options]\n"
                    << "  Hermit loras list --backend llama-cpp [options]\n"
                    << "  Hermit loras list --backend koboldcpp [options]\n"
                    << "  Hermit loras set --backend llama-cpp --request-json <json-array> [options]\n"
                    << "  Hermit backend-api request --backend <text-generation-webui|koboldcpp|style-bert-vits2|lm-studio|llama-cpp|vllm|ollama> --http-path <path> [options]\n"
                    << "  Hermit backend-api mcp --backend koboldcpp --request-json <JSON-RPC request> [options]\n"
                    << "  Hermit backend-api stream --backend <text-generation-webui|koboldcpp|style-bert-vits2|lm-studio|llama-cpp|vllm|ollama> --http-path <path> [options]\n"
                    << "  Hermit backend-api handshake --backend <text-generation-webui|koboldcpp|style-bert-vits2|lm-studio|llama-cpp|vllm|ollama> --http-path <path> [options]\n"
                    << "  Hermit backend-api websocket --backend <text-generation-webui|koboldcpp|style-bert-vits2|lm-studio|llama-cpp|vllm|ollama> --http-path <path> --websocket-receive-count <n> [--websocket-send <JSON event> ...] [--websocket-send-binary-file <file> ...]\n"
                    << "  Hermit comfyui request --comfyui-api-path <path> [--comfyui-api-method <method>] [options]\n"
                    << "  Hermit comfyui websocket --comfyui-api-path <path> --comfyui-api-websocket-receive-count <n> [--comfyui-api-websocket-send <JSON frame> ...] [--comfyui-api-websocket-send-binary-file <file> ...] [options]\n"
                    << "  Hermit comfyui <queue|queue-update|history|history-item|history-update|prompt-status|events|interrupt|free|default-workflow|workflow-templates|system-stats|view|view-metadata|i18n|web-ui> [options]\n"
                    << "  Hermit comfyui <chat-files|chat-create|chat-history|chat-waiting|chat-input|chat-reset> [--comfyui-api-options <JSON>] [options]\n"
                    << "  Hermit comfyui <deploy-summary|deploy-bundle> [--comfyui-api-options <JSON>] [--http-headers <JSON>] [options]\n"
                    << "  Hermit comfyui <object-info|models|models-folder|models-experimental|models-experimental-folder|model-preview|embeddings|extensions|features> [options]\n"
                    << "  Hermit comfyui <upload-image|upload-mask|asset-upload|asset-create-from-hash|asset-list|asset-get|asset-content|asset-update|asset-delete|asset-hash-exists|asset-tags|asset-tags-refine|asset-tags-add|asset-tags-remove|asset-seed|asset-seed-status|asset-seed-cancel|asset-prune|asset-export|asset-export-status|asset-export-url|asset-export-download> [options]\n"
                    << "  Hermit comfyui <users|user-create|userdata-list|userdata-list-v2|userdata-get|userdata-put|userdata-delete|userdata-move|settings-get|settings-set|subgraphs|subgraph|node-replacements> [options]\n"
                    << "  Hermit comfyui template-file --comfyui-template-path <module/relative-file> [options]\n"
                    << "  Hermit comfyui <jobs|job|job-cancel|jobs-cancel> [options]\n"
                    << "  Hermit stable-diffusion-api <request|stream|websocket|gradio|gradio-call|routes|pending-tasks|internal-progress|quicksettings-hint|ping|profile-startup|sysinfo|sysinfo-download|progress|interrogate|interrupt|skip|extra-single-image|extra-batch-images|png-info|options|options-set|create-embedding|create-hypernetwork|train-embedding|train-hypernetwork|cmd-flags|samplers|schedulers|upscalers|latent-upscale-modes|stable-diffusion-webui-models|stable-diffusion-webui-vae|hypernetworks|face-restorers|realesrgan-models|prompt-styles|embeddings|memory|scripts|script-info|extensions|refresh-embeddings|refresh-checkpoints|refresh-vae|unload-checkpoint|reload-checkpoint|server-kill|server-restart|server-stop> [options]\n"
                    << "  Hermit models <create|copy|delete|pull|push> --backend ollama --model-action-json <json> [options]\n"
                    << "  Hermit models info --backend text-generation-webui [options]\n"
                    << "  Hermit models editor-list --backend style-bert-vits2 [options]\n"
                    << "  Hermit editor version --backend style-bert-vits2 [options]\n"
                    << "  Hermit editor <g2p|normalize> --backend style-bert-vits2 --prompt <text> [options]\n"
                    << "  Hermit editor <synthesis|multi-synthesis> --backend style-bert-vits2 --request-json <json> --style-bert-vits2-output-file <file> [options]\n"
                    << "  Hermit editor <dictionary-list|dictionary-add|dictionary-update|dictionary-delete> --backend style-bert-vits2 [options]\n"
                    << "  Hermit models <info|model|max-length|max-context-length|soft-prompt|soft-prompts-list|version|true-max-context-length|performance|preloadstory> --backend koboldcpp [options]\n"
                    << "  Hermit models reload-config --backend koboldcpp --koboldcpp-config-filename <filename> [--model-action-json <json>] [options]\n"
                    << "  Hermit models <load|unload> --backend text-generation-webui [--model-action-json <json>] [options]\n"
                    << "  Hermit embeddings create --backend text-generation-webui [options]\n"
                    << "  Hermit embeddings create --backend <koboldcpp|lm-studio|llama-cpp|vllm|ollama> --model <model> [options]\n"
                    << "  Hermit tokenize encode --backend <llama-cpp|text-generation-webui|koboldcpp|vllm> [options]\n"
                    << "  Hermit tokenize decode --backend <llama-cpp|text-generation-webui|koboldcpp|vllm> --token-ids <id...> [options]\n"
                    << "  Hermit grammar convert --backend koboldcpp --koboldcpp-json-to-grammar <json> [options]\n"
                    << "設定ファイルの値よりコマンドラインの値が優先されます。\n\n"
                    << options_description << '\n';
            }
        }
    }
}
