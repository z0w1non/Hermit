#include <algorithm>
#include <string>

#include "core.hpp"
#include "templates.hpp"
#include "lru_impl.hpp"

namespace hermit
{
    template struct LruCache<1000>;

    Exception::Exception()
    {
        *this << error_info::Stacktrace{ boost::stacktrace::stacktrace() };
    }

    CommandMode StringToCommandMode(std::string_view name)
    {
        using Map = StringViewUnorderedMap<CommandMode>;
        static const Map macros
        {
            { "text-generation-webui", CommandMode::kTg },
            { "koboldcpp", CommandMode::kKc },
            { "lm-studio", CommandMode::kLmStudio },
            { "llama-cpp", CommandMode::kLlamaCpp },
            { "vllm", CommandMode::kVllm },
            { "ollama", CommandMode::kOllama },
            { "stable-diffusion-webui", CommandMode::kSd },
            { "style-bert-vits2", CommandMode::kSb },
            { "comfyui", CommandMode::kCu },
            { "extract-png-parameters", CommandMode::kExtractPngParameters },
            { "create-process", CommandMode::kCreateProcess },
            { "terminate-process", CommandMode::kTerminateProcess }
        };

        if (const Map::const_iterator iter{ macros.find(name) }; iter != macros.end())
        {
            return iter->second;
        }
        hermit::ThrowException(CommandLineException{} << error_info::Description{ "Unknown mode string " + std::string{ name } });
    }

    std::string ValueToString(const Value& value)
    {
        return boost::apply_visitor(ValueReferenceToStringVisitor{}, value);
    }

    std::string ValueReferenceToString(const ValueReference& value_reference)
    {
        return boost::apply_visitor(ValueReferenceToStringVisitor{}, value_reference);
    }

    Context::Context()
    {
    }

    Context::Context(const Context& ctx)
        : base{ &ctx }
    {
    }

    Context Context::MakePushed() const
    {
        return Context{ *this };
    }

    void Context::set(std::string_view key, const Value& value)
    {
        variable_map[std::string{ key }] = value;
    }

    void Context::erase(std::string_view key)
    {
        variable_map.erase(std::string{ key });
    }

    const Value* Context::get(std::string_view key) const
    {
        const std::string key_string{ key };
        const Context* current{ this };

        while (current != nullptr)
        {
            const Context::VariableMap::const_iterator map_iterator{ current->variable_map.find(key_string) };
            if (map_iterator != current->variable_map.end())
            {
                return &map_iterator->second;
            }
            current = current->base;
        }
        return nullptr;
    }

    Value* Context::get(std::string_view key)
    {
        return const_cast<Value*>(static_cast<const Context&>(*this).get(key));
    }

    StableDiffusionMode StringToStableDiffusionMode(std::string_view name)
    {
        if (name == "txt2img") return StableDiffusionMode::kTxt2img;
        if (name == "img2img") return StableDiffusionMode::kImg2img;
        hermit::ThrowException(CommandLineException{} << error_info::Description{ "Unknown stable-diffusion-webui-mode string " + std::string{ name } });
    }

    std::string StableDiffusionModeToTarget(StableDiffusionMode mode, const Config& cfg)
    {
        if (mode == StableDiffusionMode::kTxt2img)
        {
            return cfg.stable_diffusion.txt2img.target;
        }
        else if (mode == StableDiffusionMode::kImg2img)
        {
            return cfg.stable_diffusion.img2img.target;
        }
        hermit::ThrowException(LogicError{} << error_info::Description{ "Unknown stable-diffusion-webui-mode" });
    }

    LlmMode StringToLlmMode(std::string_view name)
    {
        std::string normalized{ name };
        std::replace(normalized.begin(), normalized.end(), '-', '_');
        if (normalized == "completions") return LlmMode::kCompletions;
        if (normalized == "chat_completions") return LlmMode::kChatCompletions;
        hermit::ThrowException(CommandLineException{} << error_info::Description{ "Unknown generation-mode string " + std::string{ name } });
    }

    std::string LlmModeToTarget(LlmMode mode, const Config& cfg)
    {
        if (mode == LlmMode::kCompletions)
        {
            return cfg.llm.completions_target;
        }
        else if (mode == LlmMode::kChatCompletions)
        {
            return cfg.llm.chat_completions_target;
        }
        hermit::ThrowException(LogicError{} << error_info::Description{ "Unknown stable-diffusion-webui-mode" });
    }

    Config::Cache::Callback Config::MakeLruCacheCallback()
    {
        return [this](std::string_view str) { return SendTokenCountRequest(*this, str); };
    }

    std::string ExpandMacro(std::string_view input, const Config& cfg, const Context& ctx);

} // namespace Hermit

