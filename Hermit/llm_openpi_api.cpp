#include <cstddef>
#include <cstdint>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"

#include "config.hpp"
#include "errors.hpp"
#include "filesystem.hpp"
#include "llm_api.hpp"
#include "llm_http_api_internal.hpp"
#include "string_utils.hpp"

namespace hermit::llm
{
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

            std::vector<std::uint8_t> Normalize()
            {
                std::vector<std::uint8_t> output;
                output.reserve(input_.size());
                while (position_ < input_.size()) ReadValue(output, false, 0U);
                return output;
            }

        private:
            std::size_t ReadLength(std::size_t byte_count)
            {
                EnsureAvailable(byte_count);
                std::size_t length{};
                for (std::size_t index{}; index < byte_count; ++index)
                    length = (length << 8U) | static_cast<unsigned char>(input_[position_++]);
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
                for (std::size_t index{}; index < length; ++index)
                    output.push_back(static_cast<std::uint8_t>(static_cast<unsigned char>(input_[position_++])));
            }

            void AppendStringHeader(std::vector<std::uint8_t>& output, std::size_t length)
            {
                if (length <= 31U)
                {
                    output.push_back(static_cast<std::uint8_t>(0xa0U | length));
                    return;
                }
                const std::size_t length_bytes{ length <= 0xffU ? 1U : length <= 0xffffU ? 2U : 4U };
                output.push_back(length_bytes == 1U ? 0xd9U : length_bytes == 2U ? 0xdaU : 0xdbU);
                for (std::size_t shift{ length_bytes }; shift > 0U; --shift)
                    output.push_back(static_cast<std::uint8_t>(length >> ((shift - 1U) * 8U)));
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
                const std::uint8_t marker{ static_cast<std::uint8_t>(static_cast<unsigned char>(input_[position_++])) };
                if (marker <= 0x7fU || marker >= 0xe0U || marker == 0xc0U || marker == 0xc2U || marker == 0xc3U
                    || (marker >= 0xcaU && marker <= 0xd3U))
                {
                    if (map_key) throw std::invalid_argument{ "OpenPI MessagePack map key must be a string" };
                    output.push_back(marker);
                    if (marker >= 0xcaU && marker <= 0xcbU) CopyBytes(output, marker == 0xcaU ? 4U : 8U);
                    else if (marker >= 0xccU && marker <= 0xcdU) CopyBytes(output, marker == 0xccU ? 1U : 2U);
                    else if (marker >= 0xceU && marker <= 0xcfU) CopyBytes(output, marker == 0xceU ? 4U : 8U);
                    else if (marker >= 0xd0U && marker <= 0xd3U) CopyBytes(output, 1U << (marker - 0xd0U));
                    return;
                }
                if ((marker & 0xe0U) == 0xa0U)
                {
                    output.push_back(marker);
                    CopyBytes(output, marker & 0x1fU);
                    return;
                }
                if ((marker & 0xf0U) == 0x90U)
                {
                    if (map_key) throw std::invalid_argument{ "OpenPI MessagePack map key must be a string" };
                    output.push_back(marker);
                    ReadArray(output, marker & 0x0fU, depth + 1U);
                    return;
                }
                if ((marker & 0xf0U) == 0x80U)
                {
                    if (map_key) throw std::invalid_argument{ "OpenPI MessagePack map key must be a string" };
                    output.push_back(marker);
                    ReadMap(output, marker & 0x0fU, depth + 1U);
                    return;
                }
                if (marker == 0xc4U || marker == 0xc5U || marker == 0xc6U)
                {
                    const std::size_t length{ ReadLength(marker == 0xc4U ? 1U : marker == 0xc5U ? 2U : 4U) };
                    if (map_key)
                    {
                        AppendStringHeader(output, length);
                        CopyBytes(output, length);
                        return;
                    }
                    output.push_back(marker);
                    const std::size_t length_bytes{ marker == 0xc4U ? 1U : marker == 0xc5U ? 2U : 4U };
                    for (std::size_t shift{ length_bytes }; shift > 0U; --shift)
                        output.push_back(static_cast<std::uint8_t>(length >> ((shift - 1U) * 8U)));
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
                    output.push_back(marker);
                    const std::size_t length{ ReadLength(marker == 0xd9U ? 1U : marker == 0xdaU ? 2U : 4U) };
                    const std::size_t length_bytes{ marker == 0xd9U ? 1U : marker == 0xdaU ? 2U : 4U };
                    for (std::size_t shift{ length_bytes }; shift > 0U; --shift)
                        output.push_back(static_cast<std::uint8_t>(length >> ((shift - 1U) * 8U)));
                    CopyBytes(output, length);
                    return;
                }
                if (marker == 0xdcU || marker == 0xddU)
                {
                    if (map_key) throw std::invalid_argument{ "OpenPI MessagePack map key must be a string" };
                    output.push_back(marker);
                    ReadArray(output, ReadLength(marker == 0xdcU ? 2U : 4U), depth + 1U);
                    return;
                }
                if (marker == 0xdeU || marker == 0xdfU)
                {
                    if (map_key) throw std::invalid_argument{ "OpenPI MessagePack map key must be a string" };
                    output.push_back(marker);
                    ReadMap(output, ReadLength(marker == 0xdeU ? 2U : 4U), depth + 1U);
                    return;
                }
                if (marker == 0xc1U) throw std::invalid_argument{ "OpenPI MessagePack contains a reserved marker" };
                throw std::invalid_argument{ "OpenPI MessagePack marker is unsupported" };
            }

            std::string_view input_;
            std::size_t position_{};
        };

        std::size_t GetOpenPiDtypeSize(std::string_view dtype)
        {
            const bool byte_order_not_applicable{ !dtype.empty() && dtype.front() == '|' };
            std::size_t offset{};
            if (!dtype.empty() && (dtype.front() == '<' || dtype.front() == '>' || dtype.front() == '|' || dtype.front() == '=')) offset = 1U;
            if (offset >= dtype.size()) throw std::invalid_argument{ "OpenPI ndarray dtype is invalid" };
            const char kind{ dtype[offset] };
            if (kind != 'b' && kind != 'i' && kind != 'u' && kind != 'f')
                throw std::invalid_argument{ "OpenPI ndarray dtype must be bool, integer, or floating point" };
            std::size_t size{};
            for (std::size_t index{ offset + 1U }; index < dtype.size(); ++index)
            {
                if (dtype[index] < '0' || dtype[index] > '9') throw std::invalid_argument{ "OpenPI ndarray dtype is invalid" };
                const std::size_t digit{ static_cast<std::size_t>(dtype[index] - '0') };
                if (size > (std::numeric_limits<std::size_t>::max() - digit) / 10U)
                    throw std::invalid_argument{ "OpenPI ndarray dtype size overflows" };
                size = size * 10U + digit;
            }
            if ((kind == 'b' && size != 1U) || ((kind == 'i' || kind == 'u') && size != 1U && size != 2U && size != 4U && size != 8U)
                || (kind == 'f' && size != 2U && size != 4U && size != 8U)
                || (byte_order_not_applicable && size != 1U))
                throw std::invalid_argument{ "OpenPI ndarray dtype size is unsupported" };
            return size;
        }

        std::size_t GetOpenPiElementCount(const nlohmann::json& shape)
        {
            if (!shape.is_array()) throw std::invalid_argument{ "OpenPI ndarray shape must be an integer array" };
            std::size_t count{ 1U };
            for (const nlohmann::json& dimension : shape)
            {
                if (!dimension.is_number_unsigned()
                    && (!dimension.is_number_integer() || dimension.get<std::int64_t>() < 0))
                    throw std::invalid_argument{ "OpenPI ndarray shape dimensions must be non-negative integers" };
                const std::uint64_t value{ dimension.get<std::uint64_t>() };
                if (value > std::numeric_limits<std::size_t>::max()
                    || (value != 0U && count > std::numeric_limits<std::size_t>::max() / static_cast<std::size_t>(value)))
                    throw std::invalid_argument{ "OpenPI ndarray shape is too large" };
                count *= static_cast<std::size_t>(value);
            }
            return count;
        }

        std::size_t GetOpenPiArrayByteSize(const nlohmann::json& shape, std::string_view dtype)
        {
            const std::size_t element_count{ GetOpenPiElementCount(shape) };
            const std::size_t element_size{ GetOpenPiDtypeSize(dtype) };
            if (element_count > std::numeric_limits<std::size_t>::max() / element_size)
                throw std::invalid_argument{ "OpenPI ndarray byte size overflows" };
            return element_count * element_size;
        }

        nlohmann::json PrepareOpenPiValue(nlohmann::json value)
        {
            if (value.is_array())
            {
                for (nlohmann::json& item : value) item = PrepareOpenPiValue(std::move(item));
                return value;
            }
            if (!value.is_object()) return value;
            if (value.contains("__ndarray__") && value.at("__ndarray__") == true)
            {
                if (!value.contains("dtype") || !value.at("dtype").is_string()
                    || !value.contains("shape") || !value.contains("data_base64") || !value.at("data_base64").is_string())
                    throw std::invalid_argument{ "OpenPI ndarray requires dtype, shape, and data_base64" };
                const std::size_t expected_size{ GetOpenPiArrayByteSize(value.at("shape"), value.at("dtype").get_ref<const std::string&>()) };
                const std::string& encoded_data{ value.at("data_base64").get_ref<const std::string&>() };
                if (expected_size > kMaximumOpenPiPayloadSize)
                    throw std::invalid_argument{ "OpenPI ndarray data exceeds the 64 MiB server limit" };
                const std::size_t expected_base64_size{ ((expected_size + 2U) / 3U) * 4U };
                if (encoded_data.size() != expected_base64_size)
                    throw std::invalid_argument{ "OpenPI ndarray data size does not match its shape and dtype" };
                if (!string_utils::IsBase64(encoded_data, 0U))
                    throw std::invalid_argument{ "OpenPI ndarray data_base64 is invalid" };
                std::string data{};
                if (!encoded_data.empty()) data = string_utils::Base64Decode(encoded_data);
                if (string_utils::Base64Encode(data) != encoded_data)
                    throw std::invalid_argument{ "OpenPI ndarray data_base64 is not canonical" };
                if (data.size() != expected_size)
                    throw std::invalid_argument{ "OpenPI ndarray data size does not match its shape and dtype" };
                std::vector<std::uint8_t> bytes;
                bytes.reserve(data.size());
                for (const unsigned char character : data) bytes.push_back(character);
                nlohmann::json result = nlohmann::json::object({
                    { "__ndarray__", true }, { "data", nlohmann::json::binary(std::move(bytes)) },
                    { "dtype", value.at("dtype") }, { "shape", value.at("shape") } });
                return result;
            }
            if (value.contains("__npgeneric__") && value.at("__npgeneric__") == true)
            {
                if (!value.contains("dtype") || !value.at("dtype").is_string() || !value.contains("data"))
                    throw std::invalid_argument{ "OpenPI NumPy scalar requires dtype and data" };
                GetOpenPiDtypeSize(value.at("dtype").get_ref<const std::string&>());
                nlohmann::json result = nlohmann::json::object({
                    { "__npgeneric__", true }, { "data", value.at("data") }, { "dtype", value.at("dtype") } });
                return result;
            }
            for (auto& [key, item] : value.items())
            {
                static_cast<void>(key);
                item = PrepareOpenPiValue(std::move(item));
            }
            return value;
        }

        nlohmann::json DecodeOpenPiValue(nlohmann::json value)
        {
            if (value.is_array())
            {
                for (nlohmann::json& item : value) item = DecodeOpenPiValue(std::move(item));
                return value;
            }
            if (!value.is_object()) return value;
            if (value.contains("__ndarray__") && value.at("__ndarray__") == true)
            {
                if (!value.contains("dtype") || !value.at("dtype").is_string()
                    || !value.contains("shape") || !value.contains("data") || !value.at("data").is_binary())
                    throw std::invalid_argument{ "OpenPI response ndarray marker is invalid" };
                const std::size_t expected_size{ GetOpenPiArrayByteSize(value.at("shape"), value.at("dtype").get_ref<const std::string&>()) };
                const auto& data{ value.at("data").get_binary() };
                if (data.size() != expected_size)
                    throw std::invalid_argument{ "OpenPI response ndarray data size does not match its shape and dtype" };
                const std::string_view data_view{ data.empty() ? std::string_view{}
                                                                : std::string_view{ reinterpret_cast<const char*>(data.data()), data.size() } };
                const std::string data_base64{ string_utils::Base64Encode(data_view) };
                value.erase("data");
                value["data_base64"] = data_base64;
                return value;
            }
            for (auto& [key, item] : value.items())
            {
                static_cast<void>(key);
                item = DecodeOpenPiValue(std::move(item));
            }
            return value;
        }

        nlohmann::json DecodeOpenPiResponseValue(nlohmann::json value)
        {
            try
            {
                return DecodeOpenPiValue(std::move(value));
            }
            catch (const std::exception& error)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenPI server returned an invalid NumPy value: " + std::string{ error.what() } });
            }
        }

        bool IsOpenPiNdarray(const nlohmann::json& value)
        {
            return value.is_object() && value.contains("__ndarray__") && value.at("__ndarray__").is_boolean()
                && value.at("__ndarray__").get<bool>();
        }

        std::size_t GetOpenPiRequestedSampleCount(const nlohmann::json& request)
        {
            if (!request.contains("sampling_params") || !request.at("sampling_params").is_object()
                || !request.at("sampling_params").contains("n")) return 0U;
            const nlohmann::json& count{ request.at("sampling_params").at("n") };
            if (count.is_number_unsigned())
            {
                const std::uint64_t value{ count.get<std::uint64_t>() };
                if (value == 0U || value > std::numeric_limits<std::size_t>::max())
                    throw std::invalid_argument{ "OpenPI sampling_params.n must be a positive integer" };
                return static_cast<std::size_t>(value);
            }
            if (!count.is_number_integer())
                throw std::invalid_argument{ "OpenPI sampling_params.n must be a positive integer" };
            const std::int64_t value{ count.get<std::int64_t>() };
            if (value <= 0 || static_cast<std::uint64_t>(value) > std::numeric_limits<std::size_t>::max())
                throw std::invalid_argument{ "OpenPI sampling_params.n must be a positive integer" };
            return static_cast<std::size_t>(value);
        }

        void ValidateOpenPiSampleCount(const nlohmann::json& value, std::size_t expected_sample_count)
        {
            if (expected_sample_count <= 1U) return;
            const nlohmann::json& shape{ value.at("shape") };
            if (!shape.is_array() || shape.size() != 3U || !shape.at(0).is_number_integer()
                || shape.at(0).get<std::uint64_t>() != expected_sample_count)
                throw std::invalid_argument{ "OpenPI action batch size does not match sampling_params.n" };
        }

        std::size_t GetOpenPiPositiveCapability(const nlohmann::json& config, std::string_view key)
        {
            if (!config.contains(key)) return 0U;
            const nlohmann::json& capability{ config.at(key) };
            if ((!capability.is_number_unsigned()
                    && (!capability.is_number_integer() || capability.get<std::int64_t>() <= 0))
                || capability.get<std::uint64_t>() > std::numeric_limits<std::size_t>::max())
                throw std::invalid_argument{ "OpenPI policy capability " + std::string{ key } + " must be a positive integer" };
            return static_cast<std::size_t>(capability.get<std::uint64_t>());
        }

        void ValidateOpenPiPolicyConfig(const nlohmann::json& config)
        {
            if (!config.is_object()) throw std::invalid_argument{ "OpenPI policy_server_config must be an object" };
            const std::size_t action_horizon{ GetOpenPiPositiveCapability(config, "action_horizon") };
            const std::size_t max_action_horizon{ GetOpenPiPositiveCapability(config, "max_action_horizon") };
            static_cast<void>(GetOpenPiPositiveCapability(config, "default_action_horizon"));
            static_cast<void>(GetOpenPiPositiveCapability(config, "action_dim"));
            if (action_horizon != 0U && max_action_horizon != 0U && action_horizon > max_action_horizon)
                throw std::invalid_argument{ "OpenPI action_horizon exceeds max_action_horizon" };
            if (config.contains("action_space")
                && (!config.at("action_space").is_string() || config.at("action_space").get_ref<const std::string&>().empty()))
                throw std::invalid_argument{ "OpenPI action_space capability must be a non-empty string" };
            if (config.contains("action_keys"))
            {
                const nlohmann::json& action_keys{ config.at("action_keys") };
                if (!action_keys.is_array() || action_keys.empty())
                    throw std::invalid_argument{ "OpenPI action_keys capability must be a non-empty string array" };
                std::set<std::string> unique_keys;
                for (const nlohmann::json& key : action_keys)
                {
                    if (!key.is_string() || key.get_ref<const std::string&>().empty()
                        || !unique_keys.insert(key.get<std::string>()).second)
                        throw std::invalid_argument{ "OpenPI action_keys must contain unique non-empty strings" };
                }
            }
        }

        void ValidateOpenPiActionArray(const nlohmann::json& value, const nlohmann::json& config, bool allow_legacy_vector,
            bool single_key_dictionary)
        {
            const nlohmann::json& shape{ value.at("shape") };
            static_cast<void>(GetOpenPiElementCount(shape));
            const std::size_t rank{ shape.size() };
            const std::size_t action_horizon{ GetOpenPiPositiveCapability(config, "action_horizon") };
            const std::size_t max_action_horizon{ GetOpenPiPositiveCapability(config, "max_action_horizon") };
            const std::size_t action_dim{ GetOpenPiPositiveCapability(config, "action_dim") };
            for (const nlohmann::json& dimension : shape)
            {
                if (dimension.get<std::uint64_t>() == 0U)
                    throw std::invalid_argument{ "OpenPI action ndarray dimensions must be positive" };
            }
            if (rank == 1U)
            {
                if (!allow_legacy_vector)
                    throw std::invalid_argument{ "OpenPI legacy vector actions are only supported for dense outputs" };
                if (action_horizon != 0U || max_action_horizon != 0U || action_dim != 0U || config.contains("action_keys"))
                    throw std::invalid_argument{ "OpenPI vector action cannot satisfy advertised action shape capabilities" };
                return;
            }
            if (rank != 2U && rank != 3U)
                throw std::invalid_argument{ "OpenPI action ndarray must have shape [H,D] or [B,H,D]" };
            const std::size_t horizon{ shape.at(rank == 2U ? 0U : 1U).get<std::size_t>() };
            if ((action_horizon != 0U && horizon != action_horizon)
                || (max_action_horizon != 0U && horizon > max_action_horizon))
                throw std::invalid_argument{ "OpenPI action horizon does not match advertised policy capabilities" };
            if (action_dim != 0U && (!single_key_dictionary || shape.back().get<std::size_t>() != action_dim))
                throw std::invalid_argument{ "OpenPI action dimension does not match advertised policy capability" };
        }

        nlohmann::json DecodeOpenPiInferenceResponse(nlohmann::json value, const nlohmann::json& config,
            std::size_t expected_sample_count)
        {
            const bool single_array{ IsOpenPiNdarray(value) };
            if (!single_array)
            {
                if (!value.is_object() || value.empty())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "OpenPI inference response must be an ndarray or a non-empty dictionary of ndarrays" });
                std::vector<std::size_t> action_leading_shape;
                for (const auto& [key, item] : value.items())
                {
                    static_cast<void>(key);
                    if (!IsOpenPiNdarray(item))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "OpenPI inference response dictionary values must be ndarrays" });
                    ValidateOpenPiSampleCount(item, expected_sample_count);
                    ValidateOpenPiActionArray(item, config, false, value.size() == 1U);
                    const nlohmann::json& shape{ item.at("shape") };
                    std::vector<std::size_t> leading_shape;
                    for (std::size_t index{}; index + 1U < shape.size(); ++index)
                        leading_shape.push_back(shape.at(index).get<std::size_t>());
                    if (action_leading_shape.empty()) action_leading_shape = std::move(leading_shape);
                    else if (action_leading_shape != leading_shape)
                        throw std::invalid_argument{ "OpenPI named action arrays must share leading dimensions" };
                }
                if (config.contains("action_keys"))
                {
                    std::set<std::string> actual_keys;
                    for (const auto& [key, item] : value.items())
                    {
                        static_cast<void>(item);
                        actual_keys.insert(key);
                    }
                    std::set<std::string> advertised_keys;
                    for (const nlohmann::json& key : config.at("action_keys")) advertised_keys.insert(key.get<std::string>());
                    if (actual_keys != advertised_keys)
                        throw std::invalid_argument{ "OpenPI action dictionary keys do not match advertised action_keys" };
                }
                else if (config.contains("action_dim") && value.size() > 1U)
                    throw std::invalid_argument{ "OpenPI action_dim only describes dense or single-key dictionary actions" };
            }
            else
            {
                if (config.contains("action_keys"))
                    throw std::invalid_argument{ "OpenPI action_keys requires a dictionary action response" };
                ValidateOpenPiSampleCount(value, expected_sample_count);
                ValidateOpenPiActionArray(value, config, true, true);
            }
            return DecodeOpenPiResponseValue(std::move(value));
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
            const std::vector<std::uint8_t> normalized{ normalizer.Normalize() };
            return nlohmann::json::from_msgpack(normalized);
        }
    }

    void RunVllmOmniOpenPiSession(const Config& cfg, const public_api::WebsocketFrameSessionExecutor& executor,
        const filesystem::FileReader& reader, const public_api::HttpStreamHandler& writer)
    {
        if (cfg.llm.backend_name != "vllm" || !executor || !reader || !writer || cfg.llm.api_options.empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni OpenPI session requires backend vllm, request JSON, a file reader, and a binary WebSocket session executor" });

        nlohmann::json request_document;
        try
        {
            request_document = nlohmann::json::parse(cfg.llm.api_options);
        }
        catch (const nlohmann::json::parse_error&)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{ "OpenPI request JSON is invalid" });
        }
        if (!request_document.is_object() || !request_document.contains("requests") || !request_document.at("requests").is_array()
            || request_document.at("requests").empty())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "OpenPI request JSON must contain a non-empty requests array" });

        struct Request
        {
            std::string endpoint;
            std::size_t expected_sample_count{};
            std::vector<std::uint8_t> message;
        };
        std::vector<Request> requests;
        requests.reserve(request_document.at("requests").size());
        for (const nlohmann::json& source_request : request_document.at("requests"))
        {
            if (!source_request.is_object())
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "OpenPI request entries must be objects" });
            nlohmann::json request = source_request;
            std::string endpoint{ "infer" };
            if (request.contains("endpoint"))
            {
                if (!request.at("endpoint").is_string())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{ "OpenPI request endpoint must be a string" });
                endpoint = request.at("endpoint").get<std::string>();
            }
            if (endpoint != "infer" && endpoint != "reset")
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "OpenPI request endpoint must be infer or reset" });
            std::size_t expected_sample_count{};
            try
            {
                if (endpoint == "infer") expected_sample_count = GetOpenPiRequestedSampleCount(request);
            }
            catch (const std::exception& error)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ error.what() });
            }
            request["endpoint"] = endpoint;
            try
            {
                requests.push_back({ endpoint, expected_sample_count, EncodeOpenPiMessage(PrepareOpenPiValue(std::move(request))) });
            }
            catch (const std::exception& error)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{ error.what() });
            }
        }

        Config request_config{};
        request_config.timeout_connect = cfg.timeout_connect;
        request_config.timeout_request = cfg.timeout_request;
        request_config.backend_connection = cfg.backend_connection;
        request_config.http_headers = cfg.http_headers;
        public_api::HttpRequestData request;
        try
        {
            request = internal::BuildApiRequestData(request_config, reader, "GET", "/v1/realtime/robot/openpi");
        }
        catch (const std::exception& error)
        {
            hermit::ThrowException(CommandLineException{} << error_info::Description{ error.what() });
        }
        if (!cfg.backend_connection.api_key.empty()) request.options.authorization = "Api-Key " + cfg.backend_connection.api_key;

        bool handshake_received{};
        bool awaiting_response{};
        nlohmann::json policy_config = nlohmann::json::object();
        std::size_t next_request{};
        std::size_t next_response{};
        const public_api::WebsocketFrameSource source{ [&](public_api::WebsocketMessage& message)
        {
            if (!handshake_received || awaiting_response) return public_api::WebsocketMessageSourceResult::kWait;
            if (next_request == requests.size()) return public_api::WebsocketMessageSourceResult::kDone;
            const Request& item{ requests[next_request++] };
            message.data.assign(reinterpret_cast<const char*>(item.message.data()), item.message.size());
            message.binary = true;
            awaiting_response = true;
            return public_api::WebsocketMessageSourceResult::kMessage;
        } };
        const public_api::WebsocketMessageHandler handler{ [&](const public_api::WebsocketMessage& message)
        {
            if (!message.binary)
            {
                const std::string detail{ message.data.empty() ? "unspecified text frame" : message.data };
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "OpenPI server text error: " + detail });
            }
            nlohmann::json response;
            try
            {
                response = DecodeOpenPiMessage(message.data);
            }
            catch (const std::exception& error)
            {
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "OpenPI server returned invalid MessagePack: " + std::string{ error.what() } });
            }
            if (!response.is_object())
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "OpenPI server MessagePack frame must contain an object" });

            if (response.contains("type") && response.at("type") == "error")
            {
                const std::string detail{ response.contains("message") && response.at("message").is_string()
                    ? response.at("message").get<std::string>() : response.dump() };
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "OpenPI server error: " + detail });
            }

            nlohmann::json output;
            if (!handshake_received)
            {
                try
                {
                    ValidateOpenPiPolicyConfig(response);
                }
                catch (const std::exception& error)
                {
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "OpenPI server returned invalid policy capabilities: " + std::string{ error.what() } });
                }
                policy_config = response;
                handshake_received = true;
                output = nlohmann::json::object({ { "type", "policy_server_config" }, { "config", DecodeOpenPiResponseValue(std::move(response)) } });
            }
            else
            {
                const Request& completed_request{ requests.at(next_response) };
                if (completed_request.endpoint == "reset"
                    && (!response.contains("status") || !response.at("status").is_string()
                        || response.at("status") != "reset successful"))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "OpenPI reset response must report status reset successful" });
                nlohmann::json result;
                if (completed_request.endpoint == "infer")
                {
                    try
                    {
                        result = DecodeOpenPiInferenceResponse(std::move(response), policy_config, completed_request.expected_sample_count);
                    }
                    catch (const CommandLineException&)
                    {
                        throw;
                    }
                    catch (const std::exception& error)
                    {
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "OpenPI inference response violates advertised policy capabilities: " + std::string{ error.what() } });
                    }
                }
                else result = DecodeOpenPiResponseValue(std::move(response));
                output = nlohmann::json::object({ { "endpoint", completed_request.endpoint },
                    { "result", std::move(result) } });
                awaiting_response = false;
                ++next_response;
            }
            const std::string line{ output.dump() + '\n' };
            if (!writer(line))
                hermit::ThrowException(CommandLineException{} << error_info::Description{ "OpenPI output handler stopped" });
            return next_response < requests.size() || !handshake_received || awaiting_response;
        } };
        executor(request, source, handler);
        if (!handshake_received || next_response != requests.size())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "OpenPI WebSocket ended before all policy requests received responses" });
    }
}
