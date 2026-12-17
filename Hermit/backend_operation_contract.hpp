#ifndef HERMIT_BACKEND_OPERATION_CONTRACT_HPP
#define HERMIT_BACKEND_OPERATION_CONTRACT_HPP

#include <array>
#include <string_view>

namespace hermit::llm::internal
{
    enum class Capability { kSupported, kConditional, kUnsupported };

    struct EmbeddingContract
    {
        std::string_view backend, target, input_field;
        Capability batch;
        bool model_required;
        std::string_view condition;
    };

    // Explicit route contracts. Additional routes require a separate adapter review.
    inline constexpr std::array kEmbeddingContracts{
        EmbeddingContract{ "text-generation-webui", "/v1/embeddings", "input", Capability::kSupported, false, {} },
        EmbeddingContract{ "koboldcpp", "/api/embed", "input", Capability::kSupported, true, {} },
        EmbeddingContract{ "koboldcpp", "/api/extra/embeddings", "input", Capability::kUnsupported, true, {} },
        EmbeddingContract{ "koboldcpp", "/v1/embeddings", "input", Capability::kSupported, true, {} },
        EmbeddingContract{ "lm-studio", "/v1/embeddings", "input", Capability::kSupported, true, {} },
        EmbeddingContract{ "lm-studio", "/api/v0/embeddings", "input", Capability::kUnsupported, true, {} },
        EmbeddingContract{ "llama-cpp", "/embedding", "content", Capability::kUnsupported, true, {} },
        EmbeddingContract{ "llama-cpp", "/embeddings", "input", Capability::kSupported, true, {} },
        EmbeddingContract{ "llama-cpp", "/v1/embeddings", "input", Capability::kSupported, true, {} },
        EmbeddingContract{ "vllm", "/v1/embeddings", "input", Capability::kConditional, true, "model input support" },
        EmbeddingContract{ "ollama", "/api/embed", "input", Capability::kSupported, true, {} },
        EmbeddingContract{ "ollama", "/api/embeddings", "prompt", Capability::kUnsupported, true, {} },
        EmbeddingContract{ "ollama", "/v1/embeddings", "input", Capability::kSupported, true, {} }
    };

    constexpr const EmbeddingContract* FindEmbeddingContract(std::string_view backend, std::string_view target)
    {
        for (const auto& contract : kEmbeddingContracts)
            if (contract.backend == backend && contract.target == target) return &contract;
        return nullptr;
    }

    constexpr bool ValidEmbeddingContracts()
    {
        for (std::size_t index{}; index < kEmbeddingContracts.size(); ++index)
        {
            const auto& contract = kEmbeddingContracts[index];
            if (contract.backend.empty() || contract.target.empty() || contract.target.front() != '/'
                || contract.input_field.empty() || (contract.batch == Capability::kConditional && contract.condition.empty()))
                return false;
            for (std::size_t other{}; other < index; ++other)
                if (contract.backend == kEmbeddingContracts[other].backend && contract.target == kEmbeddingContracts[other].target)
                    return false;
        }
        return true;
    }
    static_assert(ValidEmbeddingContracts());
}

#endif
