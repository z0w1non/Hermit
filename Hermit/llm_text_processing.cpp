#include <regex>
#include <ios>
#include <ostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <boost/algorithm/string.hpp>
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
        std::vector<Item> ParseItemList(std::string_view str)
        {
            std::vector<Item> result;

            const std::regex item_regex{ R"(^(?:[-*+]|[0-9a-zA-Z]+[.\)]) (.+))", std::regex_constants::ECMAScript };
            const std::regex sub_item_regex{ R"(^(?:[ \t]+)(?:[-*+]|[0-9a-zA-Z]+[.\)]) (.+))", std::regex_constants::ECMAScript };

            std::istringstream iss{ std::string{ str } };
            std::string line;
            bool is_prev_line_item{};
            while (std::getline(iss, line))
            {
                if (line.empty())
                {
                    continue;
                }
                if (std::smatch match; std::regex_match(line, match, item_regex))
                {
                    const std::string trimmed{ boost::trim_copy(match[1].str()) };
                    if (!trimmed.empty())
                    {
                        result.push_back({ trimmed });
                        is_prev_line_item = true;
                    }
                }
                else if (std::smatch match; is_prev_line_item && std::regex_match(line, match, sub_item_regex))
                {
                    const std::string trimmed{ boost::trim_copy(match[1].str()) };
                    if (!trimmed.empty())
                    {
                        result.back().descriptions.push_back(trimmed);
                    }
                }
                else
                {
                    is_prev_line_item = false;
                }
            }

            return result;
        }

        void WriteItemList(const Config& cfg, std::string_view task)
        {
            const std::vector<Item> items{ ParseItemList(task) };

            for (const Item& item : items)
            {
                std::string descriptions;
                for (const std::string& description : item.descriptions)
                {
                    descriptions += description;
                }
                filesystem::WriteFile(cfg, descriptions, item.head, std::ios::binary);
            }
        }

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
