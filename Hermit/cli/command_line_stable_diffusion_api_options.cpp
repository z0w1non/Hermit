#include <string>
#include <string_view>
#include <vector>

#include <boost/program_options.hpp>

#include "config.hpp"
#include "command_line_stable_diffusion_api_options_internal.hpp"

namespace hermit
{
    namespace command_line
    {
        namespace detail
        {
            void AddStableDiffusionApiOptions(Config& cfg, std::string_view command, std::string_view action,
                std::string_view backend, bool all_options, boost::program_options::options_description& options_description,
                const boost::program_options::options_description& http_headers_options)
            {
                namespace po = boost::program_options;
                po::options_description stable_diffusion_connection_options("Stable Diffusion connection");
                stable_diffusion_connection_options.add_options()
                    ("stable-diffusion-webui-host", po::value(&cfg.stable_diffusion.host)->default_value("localhost"), "Stable Diffusion WebUI host")
                    ("stable-diffusion-webui-port", po::value(&cfg.stable_diffusion.port)->default_value("7860"), "Stable Diffusion WebUI port")
                    ;

                po::options_description stable_diffusion_api_json_options("Stable Diffusion API JSON");
                stable_diffusion_api_json_options.add_options()
                    ("stable-diffusion-api-options", po::value(&cfg.stable_diffusion.api_options)->default_value(""), "Stable Diffusion API options as a JSON object, Gradio input array, or reset body")
                    ;

                po::options_description stable_diffusion_api_method_options("Stable Diffusion API method");
                stable_diffusion_api_method_options.add_options()
                    ("stable-diffusion-api-method", po::value(&cfg.stable_diffusion.api_method)->default_value("GET"), "Uppercase HTTP method for stable-diffusion-api request/stream: GET, POST, PUT, PATCH, DELETE, HEAD, OPTIONS; websocket is GET only")
                    ;

                po::options_description stable_diffusion_api_path_options("Stable Diffusion API path");
                stable_diffusion_api_path_options.add_options()
                    ("stable-diffusion-api-path", po::value(&cfg.stable_diffusion.api_path)->default_value("/openapi.json"), "Absolute local API path for stable-diffusion-api request/stream/websocket")
                    ;

                po::options_description stable_diffusion_api_body_options("Stable Diffusion API request body");
                stable_diffusion_api_body_options.add_options()
                    ("stable-diffusion-api-body-file", po::value(&cfg.stable_diffusion.api_body_file)->default_value(""), "Binary request body file for stable-diffusion-api request/stream")
                    ("stable-diffusion-api-content-type", po::value(&cfg.stable_diffusion.api_content_type)->default_value(""), "Content-Type override for stable-diffusion-api request/stream; control characters are rejected")
                    ;

                po::options_description stable_diffusion_api_response_options("Stable Diffusion API response headers");
                stable_diffusion_api_response_options.add_options()
                    ("stable-diffusion-api-show-response-headers", po::bool_switch(&cfg.stable_diffusion.api_show_response_headers)->default_value(false), "Print successful stable-diffusion-api request response headers to stderr (may expose credentials)")
                    ;

                po::options_description stable_diffusion_api_websocket_options("Stable Diffusion API WebSocket");
                stable_diffusion_api_websocket_options.add_options()
                    ("stable-diffusion-api-websocket-send", po::value<std::vector<std::string>>()->multitoken()->notifier([&cfg](const auto& messages) { cfg.stable_diffusion.api_websocket_messages = messages; }), "JSON object text messages to send over stable-diffusion-api websocket; JSON escapes are preserved")
                    ("stable-diffusion-api-websocket-send-binary-file", po::value<std::vector<std::string>>()->multitoken()->notifier([&cfg](const auto& files)
                    {
                        cfg.stable_diffusion.api_websocket_binary_files.insert(cfg.stable_diffusion.api_websocket_binary_files.end(), files.begin(), files.end());
                    }), "Raw binary frame file(s), resolved from path macros/config base, sent after text messages")
                    ("stable-diffusion-api-websocket-receive-count", po::value(&cfg.stable_diffusion.api_websocket_receive_count)->default_value(0), "Maximum WebSocket messages to receive (1..INT_MAX; peer may close earlier)")
                    ;

                po::options_description stable_diffusion_api_gradio_options("Gradio invocation");
                stable_diffusion_api_gradio_options.add_options()
                    ("stable-diffusion-api-gradio-function-index", po::value(&cfg.stable_diffusion.api_gradio_fn_index)->default_value(-1), "Non-negative Gradio /config dependency index to invoke; -1 means unset")
                    ;

                po::options_description stable_diffusion_api_gradio_files_options("Gradio file inputs");
                stable_diffusion_api_gradio_files_options.add_options()
                    ("stable-diffusion-api-gradio-files", po::value(&cfg.stable_diffusion.api_gradio_files)->default_value(""),
                        "Optional JSON object mapping Gradio input indexes to local file path(s); paths use macros and --path-base")
                    ;

                po::options_description stable_diffusion_api_gradio_common_options("Gradio invocation");
                stable_diffusion_api_gradio_common_options.add_options()
                    ("stable-diffusion-api-gradio-api-name", po::value(&cfg.stable_diffusion.api_gradio_api_name)->default_value(""), "Gradio API name; legacy gradio matches /config, gradio-call uses an unprefixed name")
                    ("stable-diffusion-api-gradio-session-hash", po::value(&cfg.stable_diffusion.api_gradio_session_hash)->default_value(""), "Optional Gradio session ID (letters, digits, hyphen, underscore); legacy gradio generates one, gradio-call omits it")
                    ("stable-diffusion-api-gradio-output-dir", po::value(&cfg.stable_diffusion.api_gradio_output_dir)->default_value(""), "Directory for deserialized Gradio output files; relative paths use macros and --path-base")
                    ;

                po::options_description stable_diffusion_api_gradio_path_options("Gradio route");
                stable_diffusion_api_gradio_path_options.add_options()
                    ("stable-diffusion-api-gradio-path-prefix", po::value(&cfg.stable_diffusion.api_gradio_path_prefix)->default_value(""), "Local absolute path prefix for Gradio routes; trailing slashes are removed")
                    ;
                const bool api_command{ command == "stable-diffusion-api" };
                if (all_options || api_command || (command == "generate" && backend == "stable-diffusion-webui"))
                    options_description.add(stable_diffusion_connection_options);
                const bool api_path_command{ api_command && (action == "request" || action == "stream" || action == "websocket") };
                const bool api_method_command{ api_command && (action == "request" || action == "stream") };
                const bool api_body_command{ api_command && (action == "request" || action == "stream") };
                const bool api_gradio_command{ api_command && (action == "gradio" || action == "gradio-call" || action == "gradio-info"
                    || action == "gradio-queue-status" || action == "gradio-startup-events" || action == "gradio-reset") };
                const bool api_json_command{ api_command && (action == "request" || action == "stream" || action == "gradio" || action == "gradio-call"
                    || action == "gradio-info" || action == "gradio-reset" || action == "progress" || action == "internal-progress"
                    || action == "interrogate" || action == "extra-single-image" || action == "extra-batch-images" || action == "png-info"
                    || action == "options-set" || action == "create-embedding" || action == "create-hypernetwork"
                    || action == "train-embedding" || action == "train-hypernetwork") };
                if (all_options || api_json_command) options_description.add(stable_diffusion_api_json_options);
                if (all_options || api_method_command) options_description.add(stable_diffusion_api_method_options);
                if (all_options || api_path_command) options_description.add(stable_diffusion_api_path_options);
                if (all_options || api_body_command) options_description.add(stable_diffusion_api_body_options);
                if (!all_options && api_command) options_description.add(http_headers_options);
                if (all_options || (api_command && action == "request")) options_description.add(stable_diffusion_api_response_options);
                if (all_options || (api_command && action == "websocket")) options_description.add(stable_diffusion_api_websocket_options);
                if (all_options || (api_command && action == "gradio")) options_description.add(stable_diffusion_api_gradio_options);
                if (all_options || (api_command && (action == "gradio" || action == "gradio-call")))
                    options_description.add(stable_diffusion_api_gradio_files_options);
                if (all_options || (api_command && (action == "gradio" || action == "gradio-call")))
                    options_description.add(stable_diffusion_api_gradio_common_options);
                if (all_options || api_gradio_command) options_description.add(stable_diffusion_api_gradio_path_options);
            }
        }
    }
}
