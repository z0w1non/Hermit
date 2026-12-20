#ifndef HERMIT_LLM_OPENPI_MESSAGEPACK_INTERNAL_HPP
#define HERMIT_LLM_OPENPI_MESSAGEPACK_INTERNAL_HPP

#include <cstdint>
#include <cstddef>
#include <string_view>
#include <vector>

#include "nlohmann/json.hpp"

namespace hermit::llm::internal
{
    std::vector<std::uint8_t> EncodeOpenPiMessage(const nlohmann::json& value);
    nlohmann::json DecodeOpenPiMessage(std::string_view message);
    // Requires validated Base64 and its expected decoded size.
    [[nodiscard]] std::vector<std::uint8_t> DecodeOpenPiBase64(std::string_view encoded, std::size_t expected_size);
}

#endif
