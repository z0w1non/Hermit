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

    [[nodiscard]] constexpr const EmbeddingContract* FindEmbeddingContract(std::string_view backend, std::string_view target) noexcept
    {
        for (const auto& contract : kEmbeddingContracts)
            if (contract.backend == backend && contract.target == target) return &contract;
        return nullptr;
    }

    constexpr bool ValidEmbeddingContracts() noexcept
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

    struct TokenContract
    {
        std::string_view backend, tokenize_target, detokenize_target, text_field, tokens_field;
        bool send_model, chat_messages;
    };

    inline constexpr std::array kTokenContracts{
        TokenContract{ "text-generation-webui", "/v1/internal/encode", "/v1/internal/decode", "content", "tokens", false, false },
        TokenContract{ "koboldcpp", "/api/extra/tokencount", "/api/extra/detokenize", "prompt", "ids", false, false },
        TokenContract{ "llama-cpp", "/tokenize", "/detokenize", "content", "tokens", false, false },
        TokenContract{ "vllm", "/tokenize", "/detokenize", "prompt", "tokens", true, true }
    };

    constexpr const TokenContract* FindTokenContract(std::string_view backend) noexcept
    {
        for (const auto& contract : kTokenContracts)
            if (contract.backend == backend) return &contract;
        return nullptr;
    }

    constexpr bool ValidTokenContracts() noexcept
    {
        for (std::size_t index{}; index < kTokenContracts.size(); ++index)
        {
            const auto& contract = kTokenContracts[index];
            if (contract.backend.empty() || contract.tokenize_target.empty() || contract.tokenize_target.front() != '/'
                || contract.detokenize_target.empty() || contract.detokenize_target.front() != '/'
                || contract.text_field.empty() || contract.tokens_field.empty() || (contract.chat_messages && !contract.send_model))
                return false;
            for (std::size_t other{}; other < index; ++other)
                if (contract.backend == kTokenContracts[other].backend) return false;
        }
        return true;
    }
    static_assert(ValidTokenContracts());

    enum class OperationEffect { kRead, kGenerate, kChangeState, kDelete };

    struct ModelActionContract
    {
        std::string_view backend, action, target;
        OperationEffect effect;
    };

    // Dynamic targets and overrides remain the responsibility of their adapters.
    inline constexpr std::array kModelActionContracts{
        ModelActionContract{ "ollama", "create", "/api/create", OperationEffect::kChangeState },
        ModelActionContract{ "ollama", "copy", "/api/copy", OperationEffect::kChangeState },
        ModelActionContract{ "ollama", "delete", "/api/delete", OperationEffect::kDelete },
        ModelActionContract{ "ollama", "pull", "/api/pull", OperationEffect::kChangeState },
        ModelActionContract{ "ollama", "push", "/api/push", OperationEffect::kChangeState },
        ModelActionContract{ "llama-cpp", "load", "/models/load", OperationEffect::kChangeState },
        ModelActionContract{ "llama-cpp", "unload", "/models/unload", OperationEffect::kChangeState },
        ModelActionContract{ "llama-cpp", "download", "/models", OperationEffect::kChangeState },
        ModelActionContract{ "llama-cpp", "delete", "/models", OperationEffect::kDelete },
        ModelActionContract{ "lm-studio", "load", "/api/v1/models/load", OperationEffect::kChangeState },
        ModelActionContract{ "lm-studio", "unload", "/api/v1/models/unload", OperationEffect::kChangeState },
        ModelActionContract{ "lm-studio", "download", "/api/v1/models/download", OperationEffect::kChangeState },
        ModelActionContract{ "lm-studio", "download-status", "/api/v1/models/download", OperationEffect::kRead }
    };

    constexpr const ModelActionContract* FindModelActionContract(std::string_view backend, std::string_view action) noexcept
    {
        for (const auto& contract : kModelActionContracts)
            if (contract.backend == backend && contract.action == action) return &contract;
        return nullptr;
    }

    constexpr bool ValidModelActionContracts() noexcept
    {
        for (std::size_t index{}; index < kModelActionContracts.size(); ++index)
        {
            const auto& contract = kModelActionContracts[index];
            if (contract.backend.empty() || contract.action.empty() || contract.target.empty() || contract.target.front() != '/')
                return false;
            for (std::size_t other{}; other < index; ++other)
                if (contract.backend == kModelActionContracts[other].backend && contract.action == kModelActionContracts[other].action)
                    return false;
        }
        return true;
    }
    static_assert(ValidModelActionContracts());
}

#endif
