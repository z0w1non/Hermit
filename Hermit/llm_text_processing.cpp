#include <regex>
#include <ostream>
#include <string>
#include <string_view>

#include <boost/nowide/iostream.hpp>

#include "config.hpp"
#include "filesystem.hpp"
#include "llm_api.hpp"
#include "log.hpp"
#include "runtime.hpp"
#include "string_utils.hpp"

namespace hermit
{
    namespace llm
    {
        static void WriteCodeBlockImpl(const Config& cfg, std::string_view markdown,
            const filesystem::FileWriter* writer)
        {
            if (cfg.llm.code_block_extract)
            {
                const CodeBlocks blocks{ ExtractCodeBlockFromMarkdown(markdown) };
                for (const auto& [name, code] : blocks)
                {
                    if (name == "stdout")
                    {
                        boost::nowide::cout << code << std::flush;
                    }
                    else
                    {
                        if (writer)
                        {
                            filesystem::WriteFile(cfg, code, filesystem::ComplementCodeblockExtension(name), {}, *writer);
                        }
                        else
                        {
                            filesystem::WriteFile(cfg, code, filesystem::ComplementCodeblockExtension(name), {});
                        }
                    }
                }
            }
        }

        void WriteCodeBlock(const Config& cfg, std::string_view markdown)
        {
            WriteCodeBlockImpl(cfg, markdown, nullptr);
        }

        void WriteCodeBlock(const Config& cfg, std::string_view markdown, const filesystem::FileWriter& writer)
        {
            WriteCodeBlockImpl(cfg, markdown, &writer);
        }

        CodeBlocks ExtractCodeBlockFromMarkdown(std::string_view markdown_content)
        {
            CodeBlocks result;
            const std::regex code_block_regex{ R"(```(\S+)\s*\n([\s\S]*?)```)" };

            for (std::cregex_iterator iter{ markdown_content.data(), markdown_content.data() + markdown_content.size(), code_block_regex }; iter != std::cregex_iterator{}; ++iter)
            {
                const std::cmatch match{ *iter };
                const std::string name{ SanitizeAsFilename(match[1].str()) };
                const std::string code{ match[2].str() };
                result[name] = code;
            }

            return result;
        }

        std::string RemoveReasoning(std::string_view response, std::string_view prefix, std::string_view suffix)
        {
            std::string result{ response };

            if (prefix.empty() || suffix.empty())
            {
                return result;
            }

            std::string::size_type first{};
            while ((first = result.find(prefix, first)) != std::string::npos)
            {
                const std::string::size_type last{ result.find(suffix, first + prefix.size()) };
                if (last != std::string::npos)
                {
                    const std::string::size_type remove_length{ (last + suffix.size()) - first };
                    HERMIT_LOG(info) << "Reasoning removed.\n```\n" << result.substr(first, remove_length) << "\n```\n";
                    result.erase(first, remove_length);
                }
                else
                {
                    break;
                }
            }

            if (result != response)
            {
                HERMIT_LOG(info) << "Reasoning removed.\n```\n" << result << "\n```\n";
            }

            return result;
        }

    } // namespace llm
} // namespace hermit
