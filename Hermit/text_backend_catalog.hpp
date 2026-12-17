#ifndef HERMIT_TEXT_BACKEND_CATALOG_HPP
#define HERMIT_TEXT_BACKEND_CATALOG_HPP

#include <array>
#include <cstddef>
#include <string_view>

#include "app_types.hpp"

namespace hermit
{
    struct TextBackendInfo
    {
        std::string_view name;
        CommandMode mode;
        std::string_view default_port;
        std::string_view embedding_target{};
        std::string_view tokenize_target{};
        std::string_view detokenize_target{};
    };

    inline constexpr std::array kTextBackends{
        TextBackendInfo{ "text-generation-webui", CommandMode::kTg, "5000", "/v1/embeddings", "/v1/internal/encode", "/v1/internal/decode" },
        TextBackendInfo{ "koboldcpp", CommandMode::kKc, "5001", "/api/embed", "/api/extra/tokencount", "/api/extra/detokenize" },
        TextBackendInfo{ "lm-studio", CommandMode::kLmStudio, "1234", "/v1/embeddings" },
        TextBackendInfo{ "llama-cpp", CommandMode::kLlamaCpp, "9931", "/v1/embeddings", "/tokenize", "/detokenize" },
        TextBackendInfo{ "vllm", CommandMode::kVllm, "8000", "/v1/embeddings", "/tokenize", "/detokenize" },
        TextBackendInfo{ "ollama", CommandMode::kOllama, "11434", "/api/embed" }
    };

    template<std::size_t Size>
    constexpr bool IsTextBackendCatalogValid(const std::array<TextBackendInfo, Size>& backends)
    {
        for (std::size_t index{}; index < backends.size(); ++index)
        {
            const auto& backend{ backends[index] };
            if (backend.name.empty() || backend.default_port.empty()
                || backend.embedding_target.empty() || backend.embedding_target.front() != '/') return false;
            if (backend.tokenize_target.empty() != backend.detokenize_target.empty()) return false;
            if (!backend.tokenize_target.empty()
                && (backend.tokenize_target.front() != '/' || backend.detokenize_target.front() != '/')) return false;
            for (std::size_t other{}; other < index; ++other)
                if (backend.name == backends[other].name || backend.mode == backends[other].mode) return false;
        }
        return true;
    }
    static_assert(IsTextBackendCatalogValid(kTextBackends));

    template<std::size_t Size>
    constexpr const TextBackendInfo* FindTextBackend(const std::array<TextBackendInfo, Size>& backends, std::string_view name)
    {
        for (const auto& backend : backends)
            if (backend.name == name) return &backend;
        return nullptr;
    }

    constexpr const TextBackendInfo* FindTextBackend(std::string_view name)
    {
        return FindTextBackend(kTextBackends, name);
    }

    constexpr const TextBackendInfo* FindTextBackend(CommandMode mode)
    {
        for (const auto& backend : kTextBackends)
            if (backend.mode == mode) return &backend;
        return nullptr;
    }
}

#endif
