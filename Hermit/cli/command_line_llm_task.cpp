#include <optional>
#include <string>

#include <boost/nowide/iostream.hpp>
#include <boost/program_options/variables_map.hpp>
#include <nlohmann/json.hpp>

#include "command_line_llm_task_internal.hpp"
#include "command_line_api_options_internal.hpp"
#include "config.hpp"
#include "text_backend_catalog.hpp"

namespace hermit::command_line::internal
{
    std::optional<ParseResult> ConfigureLlmTaskCommand(const std::string& command,
        const std::string& action, Config& cfg, const boost::program_options::variables_map& vm)
    {
        if (command == "chat-control")
        {
            const auto backend_option{ vm.find("backend") };
            if (action != "reasoning-end" || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "llama-cpp")
            {
                boost::nowide::cerr << "chat-control reasoning-end は --backend llama-cpp が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "chat-control reasoning-end には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "llama-cpp";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? FindTextBackend(CommandMode::kLlamaCpp)->default_port : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kCreateLlamaCppChatControl;
            return ParseResult::kSuccess;
        }
        else if (command == "stream-session")
        {
            const auto backend_option{ vm.find("backend") };
            if ((action != "resume" && action != "lookup" && action != "cancel") || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "llama-cpp")
            {
                boost::nowide::cerr << "stream-session <resume|lookup|cancel> は --backend llama-cpp が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if ((action == "lookup" && (cfg.llm.api_options.empty() || !cfg.llama_cpp.conversation_id.empty()))
                || (action != "lookup" && (cfg.llama_cpp.conversation_id.empty() || !cfg.llm.api_options.empty()))
                || (action != "resume" && cfg.llama_cpp.stream_offset != 0))
            {
                boost::nowide::cerr << "stream-session lookup は --request-json、resume/cancel は --llama-cpp-conversation-id が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "llama-cpp";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? FindTextBackend(CommandMode::kLlamaCpp)->default_port : cfg.backend_connection.port;
            cfg.command_mode = action == "resume" ? CommandMode::kResumeLlamaCppStream
                : action == "lookup" ? CommandMode::kLookupLlamaCppStreams : CommandMode::kCancelLlamaCppStream;
            return ParseResult::kSuccess;
        }
        else if (command == "apply-template")
        {
            const auto backend_option{ vm.find("backend") };
            if (action != "create" || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "llama-cpp")
            {
                boost::nowide::cerr << "apply-template create は --backend llama-cpp が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "apply-template create には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "llama-cpp";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? FindTextBackend(CommandMode::kLlamaCpp)->default_port : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kCreateLlamaCppApplyTemplate;
            return ParseResult::kSuccess;
        }
        else if (command == "batch-chat")
        {
            const auto backend_option{ vm.find("backend") };
            if (action != "create" || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "vllm")
            {
                boost::nowide::cerr << "batch-chat create は --backend vllm が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "batch-chat create には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const ParseResult model_result{ ApplyModelOption(cfg, vm, "batch-chat") };
            if (model_result != ParseResult::kSuccess) return model_result;
            cfg.llm.backend_name = "vllm";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? FindTextBackend(CommandMode::kVllm)->default_port : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kCreateVllmBatchChat;
            return ParseResult::kSuccess;
        }
        else if (command == "rerank")
        {
            const auto backend_option{ vm.find("backend") };
            const std::string backend{ backend_option == vm.end() ? "" : backend_option->second.as<std::string>() };
            const bool vllm_backend{ backend == "vllm" };
            const bool llama_cpp_backend{ backend == "llama-cpp" };
            if (action != "create" || (!vllm_backend && !llama_cpp_backend))
            {
                boost::nowide::cerr << "rerank create は --backend vllm または llama-cpp が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "rerank create には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const ParseResult model_result{ ApplyModelOption(cfg, vm, "rerank") };
            if (model_result != ParseResult::kSuccess) return model_result;
            const std::string default_path{ llama_cpp_backend ? "/reranking" : "/v1/rerank" };
            if (vm.at("http-path").defaulted()) cfg.llm.api_path = default_path;
            const bool valid_path{ llama_cpp_backend
                ? cfg.llm.api_path == "/reranking" || cfg.llm.api_path == "/rerank"
                    || cfg.llm.api_path == "/v1/rerank" || cfg.llm.api_path == "/v1/reranking"
                : cfg.llm.api_path == "/rerank" || cfg.llm.api_path == "/v1/rerank" || cfg.llm.api_path == "/v2/rerank" };
            if (!valid_path)
            {
                boost::nowide::cerr << (llama_cpp_backend
                    ? "llama.cpp rerank create の --http-path は /reranking、/rerank、/v1/rerank、/v1/reranking のいずれかです。\n"
                    : "vLLM rerank create の --http-path は /rerank、/v1/rerank、/v2/rerank のいずれかです。\n");
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = backend;
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? FindTextBackend(backend)->default_port : cfg.backend_connection.port;
            cfg.command_mode = llama_cpp_backend ? CommandMode::kCreateLlamaCppRerank : CommandMode::kCreateVllmRerank;
            return ParseResult::kSuccess;
        }
        else if ((command == "pooling" || command == "classify"))
        {
            const auto backend_option{ vm.find("backend") };
            if (action != "create" || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "vllm")
            {
                boost::nowide::cerr << command << " create は --backend vllm が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << command << " create には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const ParseResult model_result{ ApplyModelOption(cfg, vm, command) };
            if (model_result != ParseResult::kSuccess) return model_result;
            cfg.llm.backend_name = "vllm";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? FindTextBackend(CommandMode::kVllm)->default_port : cfg.backend_connection.port;
            cfg.command_mode = command == "pooling" ? CommandMode::kCreateVllmPooling : CommandMode::kCreateVllmClassify;
            return ParseResult::kSuccess;
        }
        else if (command == "score")
        {
            const auto backend_option{ vm.find("backend") };
            if (action != "create" || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "vllm")
            {
                boost::nowide::cerr << "score create は --backend vllm が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "score create には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const ParseResult model_result{ ApplyModelOption(cfg, vm, "score") };
            if (model_result != ParseResult::kSuccess) return model_result;
            if (vm.at("http-path").defaulted()) cfg.llm.api_path = "/score";
            if (cfg.llm.api_path != "/score" && cfg.llm.api_path != "/v1/score")
            {
                boost::nowide::cerr << "score create の --http-path は /score または /v1/score です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "vllm";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? FindTextBackend(CommandMode::kVllm)->default_port : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kCreateVllmScore;
            return ParseResult::kSuccess;
        }
        else if (command == "generative-score")
        {
            const auto backend_option{ vm.find("backend") };
            if (action != "create" || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "vllm")
            {
                boost::nowide::cerr << "generative-score create は --backend vllm が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "generative-score create には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const ParseResult model_result{ ApplyModelOption(cfg, vm, "generative-score") };
            if (model_result != ParseResult::kSuccess) return model_result;
            cfg.llm.backend_name = "vllm";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? FindTextBackend(CommandMode::kVllm)->default_port : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kCreateVllmGenerativeScore;
            return ParseResult::kSuccess;
        }
        else if (command == "token-generation")
        {
            const auto backend_option{ vm.find("backend") };
            if (action != "create" || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "vllm" || cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "token-generation create は --backend vllm と --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const ParseResult model_result{ ApplyModelOption(cfg, vm, "token-generation") };
            if (model_result != ParseResult::kSuccess) return model_result;
            cfg.llm.backend_name = "vllm";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? FindTextBackend(CommandMode::kVllm)->default_port : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kCreateVllmTokenGeneration;
            return ParseResult::kSuccess;
        }
        else if ((command == "render" || command == "derender"))
        {
            const auto backend_option{ vm.find("backend") };
            if (action != "create" || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "vllm")
            {
                boost::nowide::cerr << command << " create は --backend vllm が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty() || cfg.llm.api_path.empty())
            {
                boost::nowide::cerr << command << " create には --http-path と --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const bool valid_render_path{ cfg.llm.api_path == "/v1/completions/render"
                || cfg.llm.api_path == "/v1/chat/completions/render" || cfg.llm.api_path == "/v1/messages/render"
                || cfg.llm.api_path == "/v1/responses/render" || cfg.llm.api_path == "/cohere/v2/chat/render" };
            const bool valid_derender_path{ cfg.llm.api_path == "/v1/completions/derender"
                || cfg.llm.api_path == "/v1/chat/completions/derender" };
            if ((command == "render" && !valid_render_path) || (command == "derender" && !valid_derender_path))
            {
                boost::nowide::cerr << command << " create の --http-path がサポート対象外です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "vllm";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? FindTextBackend(CommandMode::kVllm)->default_port : cfg.backend_connection.port;
            cfg.command_mode = command == "render" ? CommandMode::kCreateVllmRender : CommandMode::kCreateVllmDerender;
            return ParseResult::kSuccess;
        }
        else if (command == "cohere-embed")
        {
            const auto backend_option{ vm.find("backend") };
            if (action != "create" || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "vllm")
            {
                boost::nowide::cerr << "cohere-embed create は --backend vllm が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "cohere-embed create には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const ParseResult model_result{ ApplyModelOption(cfg, vm, "cohere-embed") };
            if (model_result != ParseResult::kSuccess) return model_result;
            cfg.llm.backend_name = "vllm";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? FindTextBackend(CommandMode::kVllm)->default_port : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kCreateVllmCohereEmbed;
            return ParseResult::kSuccess;
        }
        else if (command == "cohere-chat")
        {
            const auto backend_option{ vm.find("backend") };
            if ((action != "create" && action != "stream") || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "vllm")
            {
                boost::nowide::cerr << "cohere-chat create|stream は --backend vllm が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "cohere-chat create|stream には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            const ParseResult model_result{ ApplyModelOption(cfg, vm, "cohere-chat") };
            if (model_result != ParseResult::kSuccess) return model_result;
            cfg.llm.backend_name = "vllm";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? FindTextBackend(CommandMode::kVllm)->default_port : cfg.backend_connection.port;
            cfg.command_mode = action == "stream" ? CommandMode::kStreamVllmCohereChat : CommandMode::kCreateVllmCohereChat;
            return ParseResult::kSuccess;
        }
        else if (command == "moderations")
        {
            const auto backend_option{ vm.find("backend") };
            if (action != "create" || backend_option == vm.end()
                || backend_option->second.as<std::string>() != "text-generation-webui")
            {
                boost::nowide::cerr << "moderations create は --backend text-generation-webui が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            if (cfg.llm.api_options.empty())
            {
                boost::nowide::cerr << "moderations create には --request-json が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "text-generation-webui";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? FindTextBackend(CommandMode::kTg)->default_port : cfg.backend_connection.port;
            cfg.command_mode = CommandMode::kCreateTgModerations;
            return ParseResult::kSuccess;
        }
        else if (command == "robot-policy")
        {
            const auto backend_option{ vm.find("backend") };
            const auto timeout_option{ vm.find("network-request-timeout") };
            if (action != "session" || backend_option == vm.end() || backend_option->second.as<std::string>() != "vllm")
            {
                boost::nowide::cerr << "robot-policy session は --backend vllm が必要です。\n";
                return ParseResult::kProgramOptionsError;
            }
            bool valid_script{};
            if (!cfg.llm.api_options.empty())
            {
                try
                {
                    const nlohmann::json script = nlohmann::json::parse(cfg.llm.api_options);
                    valid_script = script.is_object() && script.contains("requests") && script.at("requests").is_array()
                        && !script.at("requests").empty();
                    if (valid_script)
                    {
                        for (const nlohmann::json& request : script.at("requests"))
                            valid_script = valid_script && request.is_object();
                    }
                }
                catch (const nlohmann::json::parse_error&)
                {
                }
            }
            if (!valid_script || !cfg.llm.api_body_file.empty() || !cfg.llm.api_content_type.empty()
                || !cfg.llm.audio_file.empty() || !cfg.llm.image_file.empty() || !cfg.llm.video_file.empty())
            {
                boost::nowide::cerr << "robot-policy session には non-empty requests 配列を含む object の --request-json が必要です。raw body/media input は指定できません。\n";
                return ParseResult::kProgramOptionsError;
            }
            cfg.llm.backend_name = "vllm";
            cfg.llm.api_method = "GET";
            cfg.backend_connection.port = vm.at("backend-port").defaulted() ? FindTextBackend(CommandMode::kVllm)->default_port : cfg.backend_connection.port;
            if (timeout_option != vm.end() && timeout_option->second.defaulted()) cfg.timeout_request = 600;
            cfg.command_mode = CommandMode::kRunVllmOmniOpenPiSession;
            return ParseResult::kSuccess;
        }

        return std::nullopt;
    }
}
