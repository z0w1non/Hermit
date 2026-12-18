#ifndef HERMIT_CHAT_MEDIA_CONTRACT_INTERNAL_HPP
#define HERMIT_CHAT_MEDIA_CONTRACT_INTERNAL_HPP

#include <string_view>

namespace hermit::llm::internal
{
    struct ChatMediaContract
    {
        bool audio, video;
    };

    // Image support is handled by the chat adapter. Audio and video differ by provider.
    constexpr ChatMediaContract GetChatMediaContract(std::string_view backend)
    {
        if (backend == "llama-cpp" || backend == "vllm") return { true, true };
        if (backend == "koboldcpp" || backend == "ollama") return { true, false };
        return { false, false };
    }
}

#endif
