#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <ios>
#include <locale>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <string>
#include <utility>

#include <boost/date_time/posix_time/posix_time.hpp>
#include <boost/nowide/iostream.hpp>
#include "nlohmann/json.hpp"

#include "builtin.hpp"
#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm_api.hpp"
#include "llm_json_api.hpp"
#include "llm_tcp_api.hpp"
#include "json_object_keys_internal.hpp"
#include "log.hpp"
#include "string_utils.hpp"
#include "templates.hpp"

namespace hermit
{
    namespace llm
    {
        std::string GenerateUuidV4()
        {
            std::ostringstream oss;
            oss << std::hex << std::setfill('0');
            oss << std::setw(8) << Random<std::uint32_t>() << '-'
                << std::setw(4) << (Random<std::uint32_t>() & UINT32_C(0xFFFF)) << '-'
                << '4' << std::setw(3) << (Random<std::uint32_t>() & UINT32_C(0xFFF)) << '-'
                << std::setw(4) << ((Random<std::uint32_t>() & UINT32_C(0x3FFF)) | UINT32_C(0x8000)) << '-'
                << std::setw(12) << Random<std::uint64_t>()
                ;
            return oss.str();
        }

        std::string GenerateChatFilename()
        {
            const boost::posix_time::ptime local_time{ boost::posix_time::second_clock::local_time() };
            const boost::posix_time::time_facet* facet{ new boost::posix_time::time_facet("%Y%m%d_%H%M%S") };
            std::ostringstream oss;
            oss.imbue(std::locale(oss.getloc(), facet));
            oss << "chat_" << local_time << "_" << GenerateUuidV4() << ".json";
            return oss.str();
        }

        static void ChatCompletionsAndWriteFileImpl(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter* writer, const public_api::HttpExecutor* http_executor,
            const Tcp::RequestExecutor* tcp_executor, const filesystem::FileReader* reader)
        {
            std::string chat_file_content;
            try
            {
                chat_file_content = filesystem::ReadTextFileToString(cfg.llm.chat_file, cfg);
            }
            catch (const FileOpenException&)
            {
                ;
            }

            nlohmann::json messages;
            if (chat_file_content.empty())
            {
                messages = nlohmann::json::array();
            }
            else
            {
                try
                {
                    messages = hermit::internal::ParseJsonWithUniqueKeys(chat_file_content);
                }
                catch (const std::invalid_argument&)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Chat history requires unique JSON keys and at most 128 nesting levels" });
                }
                if (!messages.is_array())
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "Chat history must be a JSON message array" });
                }
            }

            const std::string expanded_prompt{ ExpandMacro(prompt, cfg, ctx) };
            HERMIT_LOG(debug) << "Prompt created (" << expanded_prompt.size() << " bytes)";

            const filesystem::FileReader file_reader{ reader ? *reader : filesystem::FileReader{
                [](const std::filesystem::path& path, std::ios_base::openmode mode)
                {
                    return filesystem::ReadFileToString(path, mode);
                } } };

            nlohmann::json content = nlohmann::json::array();
            content.push_back
            (
                {
                    { "type", "text" },
                    { "text", expanded_prompt }
                }
            );

            if (!cfg.llm.image_file.empty())
            {
                const ImageInfo image_info{ ImageInfo::FromFile(cfg.llm.image_file, cfg, file_reader) };
                std::string image_url{ filesystem::Base64ImageToUrl(image_info.base64_image, image_info.mime_type) };
                content.push_back
                (
                    {
                        { "type", "image_url" },
                        { "image_url", { { "url", "" } } }
                    }
                );
                content.back()["image_url"]["url"] = std::move(image_url);
            }

            if (!cfg.llm.audio_file.empty())
            {
                std::string audio_data{ string_utils::Base64Encode(
                    filesystem::ReadBinaryFileToString(cfg.llm.audio_file, cfg, file_reader)) };
                if (cfg.llm.backend_name == "vllm")
                {
                    std::string audio_format{ std::filesystem::path{ cfg.llm.audio_file }.extension().string() };
                    if (audio_format.starts_with('.')) audio_format.erase(0, 1);
                    std::transform(audio_format.begin(), audio_format.end(), audio_format.begin(), [](unsigned char character)
                    {
                        return static_cast<char>(std::tolower(character));
                    });
                    if (audio_format.empty())
                    {
                        throw std::invalid_argument{ "vLLM multimodal audio input requires a filename extension so its format can be sent" };
                    }
                    content.push_back({ { "type", "input_audio" },
                        { "input_audio", { { "format", audio_format } } } });
                }
                else
                {
                    content.push_back({ { "type", "input_audio" }, { "input_audio", nlohmann::json::object() } });
                }
                content.back()["input_audio"]["data"] = std::move(audio_data);
            }

            if (!cfg.llm.video_file.empty())
            {
                std::string video_data{ string_utils::Base64Encode(
                    filesystem::ReadBinaryFileToString(cfg.llm.video_file, cfg, file_reader)) };
                if (cfg.llm.backend_name == "vllm")
                {
                    std::string extension{ std::filesystem::path{ cfg.llm.video_file }.extension().string() };
                    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char character)
                    {
                        return static_cast<char>(std::tolower(character));
                    });
                    static constexpr std::array<std::pair<std::string_view, std::string_view>, 6> video_mime_types{{
                        { ".avi", "video/x-msvideo" }, { ".m4v", "video/x-m4v" }, { ".mkv", "video/x-matroska" },
                        { ".mov", "video/quicktime" }, { ".mp4", "video/mp4" }, { ".webm", "video/webm" }
                    }};
                    const auto mime_type{ std::find_if(video_mime_types.begin(), video_mime_types.end(),
                        [&extension](const auto& entry) { return entry.first == extension; }) };
                    if (mime_type == video_mime_types.end())
                    {
                        throw std::invalid_argument{ "vLLM multimodal video input requires a supported video filename extension" };
                    }
                    video_data.insert(0, "data:" + std::string{ mime_type->second } + ";base64,");
                    content.push_back({ { "type", "video_url" }, { "video_url", nlohmann::json::object() } });
                    content.back()["video_url"]["url"] = std::move(video_data);
                }
                else
                {
                    content.push_back({ { "type", "input_video" }, { "input_video", nlohmann::json::object() } });
                    content.back()["input_video"]["data"] = std::move(video_data);
                }
            }

            nlohmann::json user_message{ { "role", "user" } };
            user_message["content"] = std::move(content);
            messages.push_back(std::move(user_message));

            const std::string chat_filename{ cfg.llm.chat_file.empty() ? GenerateChatFilename() : cfg.llm.chat_file };

            std::string response{ http_executor
                ? SendChatCompletionsRequest(cfg, *cfg.llm.backend, messages, *http_executor)
                : tcp_executor ? SendChatCompletionsRequest(cfg, *cfg.llm.backend, messages, *tcp_executor)
                : ChatCompletions(cfg, ctx, messages) };
            response = RemoveDelimitedSections(response, cfg.llm.strip_section_start, cfg.llm.strip_section_end);
            messages.push_back
            (
                {
                    { "role", "assistant" },
                    { "content", response }
                }
            );

            if (writer)
            {
                filesystem::WriteFile(cfg, messages.dump(), chat_filename, {}, *writer);
                filesystem::WriteFile(cfg, response, cfg.llm.output_file, std::ios_base::app, *writer);
            }
            else
            {
                filesystem::WriteFile(cfg, messages.dump(), chat_filename);
                filesystem::WriteFile(cfg, response, cfg.llm.output_file, std::ios_base::app);
            }

            boost::nowide::cout << response << std::flush;

        }

        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx)
        {
            ChatCompletionsAndWriteFileImpl(cfg, prompt, ctx, nullptr, nullptr, nullptr, nullptr);
        }

        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer)
        {
            ChatCompletionsAndWriteFileImpl(cfg, prompt, ctx, &writer, nullptr, nullptr, nullptr);
        }

        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const public_api::HttpExecutor& executor, const filesystem::FileReader& reader)
        {
            ChatCompletionsAndWriteFileImpl(cfg, prompt, ctx, &writer, &executor, nullptr, &reader);
        }

        void ChatCompletionsAndWriteFile(const Config& cfg, std::string_view prompt, const Context& ctx,
            const filesystem::FileWriter& writer, const Tcp::RequestExecutor& executor, const filesystem::FileReader& reader)
        {
            ChatCompletionsAndWriteFileImpl(cfg, prompt, ctx, &writer, nullptr, &executor, &reader);
        }


    } // namespace llm
} // namespace hermit
