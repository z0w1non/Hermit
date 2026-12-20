#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string_view>
#include <vector>

#include <boost/endian/conversion.hpp>
#include <boost/archive/iterators/binary_from_base64.hpp>
#include <boost/archive/iterators/transform_width.hpp>

#include "nlohmann/json.hpp"

#include "llm_openpi_messagepack_internal.hpp"

namespace hermit::llm::internal
{
    std::vector<std::uint8_t> DecodeOpenPiBase64(std::string_view encoded, std::size_t expected_size)
    {
        if (encoded.empty()) return {};
        using namespace boost::archive::iterators;
        using Iterator = transform_width<binary_from_base64<std::string_view::const_iterator>, 8, 6>;
        const auto end{ encoded.find_last_not_of('=') };
        const auto trimmed{ encoded.substr(0, end + 1U) };
        std::vector<std::uint8_t> bytes;
        bytes.reserve(expected_size);
        bytes.insert(bytes.end(), Iterator{ trimmed.begin() }, Iterator{ trimmed.end() });
        if (bytes.size() > expected_size) bytes.resize(expected_size);
        return bytes;
    }

    namespace
    {
        constexpr std::size_t kMaximumOpenPiPayloadSize{ 64U * 1024U * 1024U };
        constexpr std::size_t kMaximumOpenPiNestingDepth{ 256U };
        class MessagePackStringKeyNormalizer
        {
        public:
            explicit MessagePackStringKeyNormalizer(std::string_view input) : input_{ input }
            {
            }

            bool Normalize(std::vector<std::uint8_t>& output)
            {
                while (position_ < input_.size()) ReadValue(output, false, 0U);
                return normalizing_;
            }

        private:
            void AppendByte(std::vector<std::uint8_t>& output, std::uint8_t value) const
            {
                if (normalizing_) output.push_back(value);
            }

            void BeginNormalization(std::vector<std::uint8_t>& output, std::size_t prefix)
            {
                if (normalizing_) return;
                output.reserve(input_.size());
                output.insert(output.end(), input_.begin(), input_.begin() + prefix);
                normalizing_ = true;
            }

            std::size_t ReadLength(std::size_t byte_count)
            {
                EnsureAvailable(byte_count);
                const auto* data{ reinterpret_cast<const unsigned char*>(input_.data() + position_) };
                const std::size_t length{ byte_count == 1U ? data[0] : byte_count == 2U
                    ? boost::endian::endian_load<std::uint16_t, 2, boost::endian::order::big>(data)
                    : boost::endian::endian_load<std::uint32_t, 4, boost::endian::order::big>(data) };
                position_ += byte_count;
                return length;
            }

            void EnsureAvailable(std::size_t length) const
            {
                if (length > input_.size() - position_)
                    throw std::invalid_argument{ "OpenPI MessagePack payload is truncated" };
            }

            void CopyBytes(std::vector<std::uint8_t>& output, std::size_t length)
            {
                EnsureAvailable(length);
                if (normalizing_)
                    output.insert(output.end(), input_.begin() + position_, input_.begin() + position_ + length);
                position_ += length;
            }

            void AppendStringHeader(std::vector<std::uint8_t>& output, std::size_t length)
            {
                if (length <= 31U)
                {
                    AppendByte(output, static_cast<std::uint8_t>(0xa0U | length));
                    return;
                }
                const std::size_t length_bytes{ length <= 0xffU ? 1U : length <= 0xffffU ? 2U : 4U };
                AppendByte(output, length_bytes == 1U ? 0xd9U : length_bytes == 2U ? 0xdaU : 0xdbU);
                for (std::size_t shift{ length_bytes }; shift > 0U; --shift)
                    AppendByte(output, static_cast<std::uint8_t>(length >> ((shift - 1U) * 8U)));
            }

            void ReadMap(std::vector<std::uint8_t>& output, std::size_t count, std::size_t depth)
            {
                for (std::size_t index{}; index < count; ++index)
                {
                    ReadValue(output, true, depth);
                    ReadValue(output, false, depth);
                }
            }

            void ReadArray(std::vector<std::uint8_t>& output, std::size_t count, std::size_t depth)
            {
                for (std::size_t index{}; index < count; ++index) ReadValue(output, false, depth);
            }

            void ReadValue(std::vector<std::uint8_t>& output, bool map_key, std::size_t depth)
            {
                if (depth > kMaximumOpenPiNestingDepth)
                    throw std::invalid_argument{ "OpenPI MessagePack nesting depth exceeds the supported limit" };
                EnsureAvailable(1U);
                const std::size_t marker_position{ position_ };
                const std::uint8_t marker{ static_cast<std::uint8_t>(static_cast<unsigned char>(input_[position_++])) };
                if (marker <= 0x7fU || marker >= 0xe0U || marker == 0xc0U || marker == 0xc2U || marker == 0xc3U
                    || (marker >= 0xcaU && marker <= 0xd3U))
                {
                    if (map_key) throw std::invalid_argument{ "OpenPI MessagePack map key must be a string" };
                    AppendByte(output, marker);
                    if (marker >= 0xcaU && marker <= 0xcbU) CopyBytes(output, marker == 0xcaU ? 4U : 8U);
                    else if (marker >= 0xccU && marker <= 0xcdU) CopyBytes(output, marker == 0xccU ? 1U : 2U);
                    else if (marker >= 0xceU && marker <= 0xcfU) CopyBytes(output, marker == 0xceU ? 4U : 8U);
                    else if (marker >= 0xd0U && marker <= 0xd3U) CopyBytes(output, 1U << (marker - 0xd0U));
                    return;
                }
                if ((marker & 0xe0U) == 0xa0U)
                {
                    AppendByte(output, marker);
                    CopyBytes(output, marker & 0x1fU);
                    return;
                }
                if ((marker & 0xf0U) == 0x90U)
                {
                    if (map_key) throw std::invalid_argument{ "OpenPI MessagePack map key must be a string" };
                    AppendByte(output, marker);
                    ReadArray(output, marker & 0x0fU, depth + 1U);
                    return;
                }
                if ((marker & 0xf0U) == 0x80U)
                {
                    if (map_key) throw std::invalid_argument{ "OpenPI MessagePack map key must be a string" };
                    AppendByte(output, marker);
                    ReadMap(output, marker & 0x0fU, depth + 1U);
                    return;
                }
                if (marker == 0xc4U || marker == 0xc5U || marker == 0xc6U)
                {
                    const std::size_t length{ ReadLength(marker == 0xc4U ? 1U : marker == 0xc5U ? 2U : 4U) };
                    if (map_key)
                    {
                        BeginNormalization(output, marker_position);
                        AppendStringHeader(output, length);
                        CopyBytes(output, length);
                        return;
                    }
                    AppendByte(output, marker);
                    const std::size_t length_bytes{ marker == 0xc4U ? 1U : marker == 0xc5U ? 2U : 4U };
                    for (std::size_t shift{ length_bytes }; shift > 0U; --shift)
                        AppendByte(output, static_cast<std::uint8_t>(length >> ((shift - 1U) * 8U)));
                    CopyBytes(output, length);
                    return;
                }
                if (marker == 0xc7U || marker == 0xc8U || marker == 0xc9U
                    || (marker >= 0xd4U && marker <= 0xd8U))
                {
                    throw std::invalid_argument{ "OpenPI MessagePack extension values are unsupported" };
                }
                if (marker == 0xd9U || marker == 0xdaU || marker == 0xdbU)
                {
                    AppendByte(output, marker);
                    const std::size_t length{ ReadLength(marker == 0xd9U ? 1U : marker == 0xdaU ? 2U : 4U) };
                    const std::size_t length_bytes{ marker == 0xd9U ? 1U : marker == 0xdaU ? 2U : 4U };
                    for (std::size_t shift{ length_bytes }; shift > 0U; --shift)
                        AppendByte(output, static_cast<std::uint8_t>(length >> ((shift - 1U) * 8U)));
                    CopyBytes(output, length);
                    return;
                }
                if (marker == 0xdcU || marker == 0xddU)
                {
                    if (map_key) throw std::invalid_argument{ "OpenPI MessagePack map key must be a string" };
                    AppendByte(output, marker);
                    ReadArray(output, ReadLength(marker == 0xdcU ? 2U : 4U), depth + 1U);
                    return;
                }
                if (marker == 0xdeU || marker == 0xdfU)
                {
                    if (map_key) throw std::invalid_argument{ "OpenPI MessagePack map key must be a string" };
                    AppendByte(output, marker);
                    ReadMap(output, ReadLength(marker == 0xdeU ? 2U : 4U), depth + 1U);
                    return;
                }
                if (marker == 0xc1U) throw std::invalid_argument{ "OpenPI MessagePack contains a reserved marker" };
                throw std::invalid_argument{ "OpenPI MessagePack marker is unsupported" };
            }

            std::string_view input_;
            std::size_t position_{};
            bool normalizing_{};
        };
    }
        std::vector<std::uint8_t> EncodeOpenPiMessage(const nlohmann::json& value)
        {
            std::vector<std::uint8_t> message{ nlohmann::json::to_msgpack(value) };
            if (message.size() > kMaximumOpenPiPayloadSize)
                throw std::invalid_argument{ "OpenPI MessagePack request exceeds the 64 MiB server limit" };
            return message;
        }

        nlohmann::json DecodeOpenPiMessage(std::string_view message)
        {
            if (message.size() > kMaximumOpenPiPayloadSize)
                throw std::invalid_argument{ "OpenPI MessagePack response exceeds the 64 MiB server limit" };
            MessagePackStringKeyNormalizer normalizer{ message };
            std::vector<std::uint8_t> normalized;
            if (!normalizer.Normalize(normalized))
                return nlohmann::json::from_msgpack(message.begin(), message.end());
            return nlohmann::json::from_msgpack(normalized);
        }
}
