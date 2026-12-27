#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <istream>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <boost/nowide/iostream.hpp>
#include <boost/nowide/fstream.hpp>
#include <nlohmann/json.hpp>

#include "config.hpp"
#include "filesystem.hpp"
#include "json_object_keys_internal.hpp"
#include "text_backend_catalog.hpp"

#include "cli/request_json_input_internal.hpp"

namespace hermit::command_line::detail
{
    namespace
    {
        constexpr std::size_t kMaxJsonBytes{ 16 * 1024 * 1024 };

        std::string ReadJson(std::istream& input)
        {
            std::string result;
            std::array<char, 8192> buffer{};
            while (input)
            {
                input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
                const auto count{ static_cast<std::size_t>(input.gcount()) };
                if (count > kMaxJsonBytes - result.size()) throw std::length_error{ "JSON input exceeds 16 MiB" };
                result.append(buffer.data(), count);
            }
            if (input.bad()) throw std::runtime_error{ "Unable to read JSON input" };
            return result;
        }

        nlohmann::ordered_json ParseJson(const std::string& text)
        {
            if (text.size() > kMaxJsonBytes) throw std::length_error{ "JSON input exceeds 16 MiB" };
            if (text.find('\0') != std::string::npos) throw std::invalid_argument{ "Invalid JSON input" };
            // Preserve integer values within the JSON library's 64-bit integer range.
            for (std::size_t index{}; index < text.size(); ++index)
            {
                if (text[index] == '"')
                {
                    for (++index; index < text.size() && text[index] != '"'; ++index)
                    {
                        if (text[index] == '\\') ++index;
                    }
                }
                else if (text[index] == '-' || (text[index] >= '0' && text[index] <= '9'))
                {
                    const std::size_t start{ index };
                    while (index < text.size() && ((text[index] >= '0' && text[index] <= '9')
                        || text[index] == '-' || text[index] == '+' || text[index] == '.'
                        || text[index] == 'e' || text[index] == 'E')) ++index;
                    const auto token{ std::string_view{ text }.substr(start, index - start) };
                    if (token.find_first_of(".eE") == std::string_view::npos)
                    {
                        std::errc error{};
                        if (token.front() == '-')
                        {
                            std::int64_t number{};
                            error = std::from_chars(token.data(), token.data() + token.size(), number).ec;
                        }
                        else
                        {
                            std::uint64_t number{};
                            error = std::from_chars(token.data(), token.data() + token.size(), number).ec;
                        }
                        if (error == std::errc::result_out_of_range) throw std::invalid_argument{ "Integer out of range" };
                    }
                    --index;
                }
            }
            return internal::ParseOrderedJsonWithUniqueKeys(text);
        }

        nlohmann::json DescribeJson(const nlohmann::json& value)
        {
            if (value.is_object())
            {
                auto properties = nlohmann::json::object();
                for (auto it = value.begin(); it != value.end(); ++it) properties[it.key()] = DescribeJson(it.value());
                return nlohmann::json{ { "type", "object" }, { "properties", properties } };
            }
            if (value.is_array()) return nlohmann::json{ { "type", "array" } };
            const char* type{ value.is_string() ? "string" : value.is_boolean() ? "boolean"
                : value.is_number_integer() ? "integer" : value.is_number() ? "number" : "null" };
            return nlohmann::json{ { "type", type } };
        }

        nlohmann::json MakeTemplate(const nlohmann::json& value)
        {
            if (value.is_object())
            {
                auto result = nlohmann::json::object();
                for (auto it = value.begin(); it != value.end(); ++it) result[it.key()] = MakeTemplate(it.value());
                return result;
            }
            if (value.is_array()) return nlohmann::json::array();
            if (value.is_string()) return "";
            if (value.is_boolean()) return false;
            if (value.is_number()) return 0;
            return nullptr;
        }
    }

    bool ValidateDedicatedJsonOptions(const Config& cfg)
    {
        const std::pair<const char*, const std::string*> options[]{
            { "--embedding-options", &cfg.llm.embedding_options },
            { "--tokenize-json", &cfg.llm.tokenize_options },
            { "--model-action-json", &cfg.llm.model_action_options },
            { "--ollama-model-info-json", &cfg.ollama.model_info_options }
        };
        for (const auto& [name, value] : options)
        {
            if (value->empty()) continue;
            try { static_cast<void>(ParseJson(*value)); }
            catch (const nlohmann::json::exception&)
            {
                boost::nowide::cerr << name << " requires valid JSON.\n";
                return false;
            }
            catch (const std::invalid_argument&)
            {
                boost::nowide::cerr << name << " requires unique JSON keys, at most 128 nesting levels, and integers in range.\n";
                return false;
            }
            catch (const std::length_error&)
            {
                boost::nowide::cerr << name << " exceeds the 16 MiB JSON input limit.\n";
                return false;
            }
        }
        return true;
    }

    bool PrepareRequestJson(Config& cfg, std::istream& input)
    {
        auto& options{ cfg.llm };
        const bool edits{ !options.api_merge_patch.empty() || !options.api_json_sets.empty() };
        if ((!options.api_json_file.empty() && !options.api_options.empty())
            || ((!options.api_json_file.empty() || !options.api_options.empty() || edits) && !options.api_body_file.empty()))
        {
            boost::nowide::cerr << "--request-json と --request-json-file は一方だけを指定してください。"
                << " --request-body-file を使う場合は JSON 入力と編集を外してください。\n";
            return false;
        }
        if (options.api_json_file.empty() && options.api_options.empty() && !edits) return true;
        std::size_t error_line{ 1 };
        std::size_t error_column{ 1 };
        const char* stage{ "input" };
        std::size_t assignment_index{};
        const auto write_stage = [&]()
        {
            boost::nowide::cerr << " (" << stage;
            if (assignment_index != 0) boost::nowide::cerr << " " << assignment_index;
            boost::nowide::cerr << ").\n";
        };
        const auto parse = [&](const std::string& text)
        {
            error_line = 1;
            error_column = 1;
            try { return ParseJson(text); }
            catch (const nlohmann::json::parse_error& error)
            {
                const std::size_t offset{ std::min(text.size(), error.byte == 0 ? 0 : error.byte - 1) };
                for (std::size_t index{}; index < offset; ++index)
                {
                    if (text[index] == '\n') { ++error_line; error_column = 1; }
                    else ++error_column;
                }
                throw;
            }
        };
        try
        {
            std::string loaded_source;
            if (options.api_json_file == "-") loaded_source = ReadJson(input);
            else if (!options.api_json_file.empty())
            {
                boost::nowide::ifstream file{ filesystem::StringToPathByConfig(options.api_json_file, cfg), std::ios::binary };
                if (!file.is_open()) throw std::runtime_error{ "Unable to open JSON input" };
                loaded_source = ReadJson(file);
            }
            const std::string empty_source{ "{}" };
            const std::string& source{ !options.api_json_file.empty() ? loaded_source
                : !options.api_options.empty() ? options.api_options : empty_source };
            nlohmann::ordered_json document = parse(source);
            if (!options.api_merge_patch.empty())
            {
                stage = "merge-patch";
                const auto patch = parse(options.api_merge_patch);
                if (!patch.is_object() || !document.is_object()) throw std::invalid_argument{ "Merge patch requires objects" };
                document.merge_patch(patch);
            }
            for (const auto& assignment : options.api_json_sets)
            {
                stage = "set";
                ++assignment_index;
                const auto separator{ assignment.find('=') };
                if (separator == std::string::npos || separator == 0) throw std::invalid_argument{ "Invalid JSON assignment" };
                const nlohmann::ordered_json::json_pointer pointer{ assignment.substr(0, separator) };
                if (pointer.empty()) throw std::invalid_argument{ "Root assignment is not supported" };
                auto& parent{ document.at(pointer.parent_pointer()) };
                const auto key{ pointer.back() };
                if (!parent.is_object() && !parent.is_array()) throw std::invalid_argument{ "Invalid JSON parent" };
                auto value = parse(assignment.substr(separator + 1));
                if (parent.is_array()) document.at(pointer) = std::move(value);
                else parent[key] = std::move(value);
            }
            if (edits || !options.api_json_file.empty()) options.api_options = document.dump();
            return true;
        }
        catch (const nlohmann::json::parse_error& error)
        {
            boost::nowide::cerr << "Invalid JSON at byte " << error.byte << " (line " << error_line
                << ", byte column " << error_column << ")";
            write_stage();
        }
        catch (const nlohmann::json::exception& error)
        {
            boost::nowide::cerr << "Invalid JSON operation " << error.id;
            write_stage();
        }
        catch (const std::invalid_argument& error)
        {
            boost::nowide::cerr << (std::string_view{ error.what() } == "Duplicate JSON object key"
                ? "Duplicate JSON object key" : "Invalid JSON assignment or input");
            write_stage();
        }
        catch (const std::length_error&)
        {
            boost::nowide::cerr << "JSON input exceeds the 16 MiB limit";
            write_stage();
        }
        catch (const std::bad_alloc&) { throw; }
        catch (const std::exception&)
        {
            boost::nowide::cerr << "Invalid JSON input, file, or assignment";
            write_stage();
        }
        return false;
    }

    const char* RequestJsonSource(const Config& cfg)
    {
        if (!cfg.llm.api_json_file.empty()) return cfg.llm.api_json_file == "-" ? "stdin" : "file";
        for (const auto& [name, source] : cfg.explicit_option_origins)
        {
            if (name == "request-json") return "inline";
        }
        if (!cfg.llm.api_merge_patch.empty() || !cfg.llm.api_json_sets.empty()) return "edits";
        return cfg.llm.api_options.empty() ? "empty" : "inline";
    }

    std::string InspectGenerationSources(const Config& cfg)
    {
        const auto origin = [&cfg](std::string_view option)
        {
            for (const auto& [name, source] : cfg.explicit_option_origins)
                if (name == option) return source;
            return std::string{ "default" };
        };
        const auto input = [&origin](bool has_inline, const char* inline_option, const char* file_option)
        {
            return nlohmann::json{ { "kind", has_inline ? "inline" : "file" },
                { "origin", origin(has_inline ? inline_option : file_option) } };
        };
        auto inputs = nlohmann::json::object();
        if (cfg.command_mode == CommandMode::kSd)
        {
            inputs["prompt"] = input(!cfg.stable_diffusion.common.prompt.empty(),
                "stable-diffusion-webui-prompt", "stable-diffusion-webui-prompt-file");
            inputs["negative_prompt"] = input(!cfg.stable_diffusion.common.negative_prompt.empty(),
                "stable-diffusion-webui-negative-prompt", "stable-diffusion-webui-negative-prompt-file");
        }
        else if (cfg.command_mode == CommandMode::kSb)
            inputs["text"] = input(!cfg.sb.text.empty(), "style-bert-vits2-text", "style-bert-vits2-text-file");
        else if (cfg.command_mode == CommandMode::kCu)
            inputs["prompt"] = input(!cfg.cu.prompt.empty(), "comfyui-prompt", "comfyui-prompt-file");
        else inputs["prompt"] = input(!cfg.llm.prompt.empty(), "prompt", "prompt-file");

        auto options = nlohmann::json::object();
        for (const char* name : { "backend", "model", "generation-mode", "max-tokens", "temperature", "top-p",
            "seed", "stop-sequence", "presence-penalty", "frequency-penalty", "request-json",
            "request-json-file", "request-merge-patch", "request-set" })
        {
            const auto source = origin(name);
            if (source != "default") options[name] = source;
        }
        auto report = nlohmann::json{ { "scope", "generation-sources" }, { "input_sources", inputs },
            { "explicit_options", options } };
        if (FindTextBackend(cfg.command_mode))
        {
            const auto body = nlohmann::json::parse(cfg.llm.api_options.empty() ? "{}" : cfg.llm.api_options);
            auto fields = nlohmann::json::object();
            for (const auto& [option, field] : { std::pair{ "max-tokens", "max_tokens" },
                { "temperature", "temperature" }, { "top-p", "top_p" }, { "seed", "seed" },
                { "stop-sequence", "stop" }, { "presence-penalty", "presence_penalty" },
                { "frequency-penalty", "frequency_penalty" } })
            {
                const auto source = origin(option);
                fields[option] = source != "default" ? source
                    : body.is_object() && body.contains(field) ? "request-json" : "unspecified";
            }
            report["common_option_sources"] = std::move(fields);
        }
        return report.dump();
    }

    std::string InspectRequestJson(const Config& cfg)
    {
        const auto& mode{ cfg.llm.api_json_inspect };
        const auto document = nlohmann::json::parse(cfg.llm.api_options.empty() ? "{}" : cfg.llm.api_options);
        if (mode == "template") return MakeTemplate(document).dump(2);
        if (mode == "schema")
        {
            auto schema = DescribeJson(document);
            schema["$schema"] = "https://json-schema.org/draft/2020-12/schema";
            schema["description"] = "Observed input structure; backend constraints are validated separately.";
            return schema.dump(2);
        }
        if (mode != "validate" && mode != "preview") throw std::invalid_argument{ "Invalid request-inspect mode" };
        const char* source{ RequestJsonSource(cfg) };
        if (mode == "validate") return nlohmann::json{ { "valid", true }, { "scope", "json-input" },
            { "source", source } }.dump();
        const char* type{ document.is_object() ? "object" : document.is_array() ? "array"
            : document.is_string() ? "string" : document.is_number() ? "number"
            : document.is_boolean() ? "boolean" : "null" };
        return nlohmann::json{ { "scope", "json-input" }, { "source", source }, { "type", type },
            { "size", document.is_structured() ? document.size() : 1 } }.dump();
    }
}
