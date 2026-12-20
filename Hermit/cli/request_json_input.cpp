#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <istream>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

#include <boost/nowide/iostream.hpp>
#include <boost/nowide/fstream.hpp>
#include <nlohmann/json.hpp>

#include "config.hpp"
#include "filesystem.hpp"
#include "json_object_keys_internal.hpp"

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

        nlohmann::json ParseJson(const std::string& text)
        {
            if (text.size() > kMaxJsonBytes) throw std::length_error{ "JSON input exceeds 16 MiB" };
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
            return internal::ParseJsonWithUniqueKeys(text);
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
            try { static_cast<void>(hermit::internal::ParseJsonWithUniqueKeys(*value)); }
            catch (const nlohmann::json::exception&)
            {
                boost::nowide::cerr << name << " requires valid JSON.\n";
                return false;
            }
            catch (const std::invalid_argument&)
            {
                boost::nowide::cerr << name << " requires unique JSON keys and at most 128 nesting levels.\n";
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
            boost::nowide::cerr << "JSON input and raw body options cannot be combined.\n";
            return false;
        }
        if (options.api_json_file.empty() && options.api_options.empty() && !edits) return true;
        std::size_t error_line{ 1 };
        std::size_t error_column{ 1 };
        const auto parse = [&](const std::string& text)
        {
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
            std::string source{ options.api_options };
            if (options.api_json_file == "-") source = ReadJson(input);
            else if (!options.api_json_file.empty())
            {
                boost::nowide::ifstream file{ filesystem::StringToPathByConfig(options.api_json_file, cfg), std::ios::binary };
                if (!file.is_open()) throw std::runtime_error{ "Unable to open JSON input" };
                source = ReadJson(file);
            }
            else if (source.empty()) source = "{}";
            nlohmann::json document = parse(source);
            if (!options.api_merge_patch.empty())
            {
                const auto patch = parse(options.api_merge_patch);
                if (!patch.is_object() || !document.is_object()) throw std::invalid_argument{ "Merge patch requires objects" };
                document.merge_patch(patch);
            }
            for (const auto& assignment : options.api_json_sets)
            {
                const auto separator{ assignment.find('=') };
                if (separator == std::string::npos || separator == 0) throw std::invalid_argument{ "Invalid JSON assignment" };
                const nlohmann::json::json_pointer pointer{ assignment.substr(0, separator) };
                if (pointer.empty()) throw std::invalid_argument{ "Root assignment is not supported" };
                auto& parent{ document.at(pointer.parent_pointer()) };
                const auto key{ pointer.back() };
                if (!parent.is_object() && !parent.is_array()) throw std::invalid_argument{ "Invalid JSON parent" };
                const auto value = parse(assignment.substr(separator + 1));
                if (parent.is_array()) document.at(pointer) = value;
                else parent[key] = value;
            }
            options.api_options = edits || !options.api_json_file.empty() ? document.dump() : source;
            return true;
        }
        catch (const nlohmann::json::parse_error& error)
        {
            boost::nowide::cerr << "Invalid JSON at byte " << error.byte << " (line " << error_line
                << ", byte column " << error_column << ").\n";
        }
        catch (const nlohmann::json::exception& error)
        {
            boost::nowide::cerr << "Invalid JSON operation (" << error.id << ").\n";
        }
        catch (const std::invalid_argument& error)
        {
            boost::nowide::cerr << (std::string_view{ error.what() } == "Duplicate JSON object key"
                ? "Duplicate JSON object key.\n" : "Invalid JSON assignment or input.\n");
        }
        catch (const std::bad_alloc&) { throw; }
        catch (const std::exception&)
        {
            boost::nowide::cerr << "Invalid JSON input, file, or assignment.\n";
        }
        return false;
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
        const char* source{ !cfg.llm.api_json_file.empty() ? (cfg.llm.api_json_file == "-" ? "stdin" : "file")
            : !cfg.llm.api_options.empty() ? "inline" : "empty" };
        if (mode == "validate") return nlohmann::json{ { "valid", true }, { "scope", "json-input" },
            { "source", source } }.dump();
        const char* type{ document.is_object() ? "object" : document.is_array() ? "array"
            : document.is_string() ? "string" : document.is_number() ? "number"
            : document.is_boolean() ? "boolean" : "null" };
        return nlohmann::json{ { "scope", "json-input" }, { "source", source }, { "type", type },
            { "size", document.is_structured() ? document.size() : 1 } }.dump();
    }
}
