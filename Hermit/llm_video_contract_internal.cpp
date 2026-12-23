#include <algorithm>
#include <cctype>
#include <filesystem>
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <boost/container/flat_set.hpp>
#include <nlohmann/json.hpp>

#include "config.hpp"
#include "generation_json_internal.hpp"
#include "errors.hpp"
#include "llm_video_contract_internal.hpp"
#include "string_utils.hpp"

namespace hermit::llm::internal
{
    bool IsSafeVideoFieldName(std::string_view field)
    {
        return !field.empty() && std::all_of(field.begin(), field.end(), [](unsigned char character)
        {
            return std::isalnum(character) || character == '_' || character == '-' || character == '.'
                || character == '[' || character == ']';
        });
    }

    std::string VideoFilename(const std::filesystem::path& path)
    {
        std::string filename{ path.filename().string() };
        for (char& character : filename)
            if (!(std::isalnum(static_cast<unsigned char>(character)) || character == '.' || character == '-'
                || character == '_')) character = '_';
        if (filename.empty() || filename == "." || filename == "..") return "upload.bin";
        return filename;
    }
    std::string DecodeVideoMedia(const nlohmann::json& value, std::string_view operation,
        std::string_view label, bool npz_archive)
    {
        const std::string& encoded{ value.get_ref<const std::string&>() };
        if (!string_utils::IsBase64(encoded, 4U))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni " + std::string{ operation } + " " + std::string{ label } + " must contain valid base64" });
        std::string bytes{ string_utils::Base64Decode(encoded) };
        const bool valid_mp4{ !npz_archive && bytes.size() >= 12U && std::string_view{ bytes }.substr(4U, 4U) == "ftyp" };
        const bool valid_npz{ npz_archive && bytes.size() >= 4U && bytes[0] == 'P' && bytes[1] == 'K'
            && ((static_cast<unsigned char>(bytes[2]) == 3U && static_cast<unsigned char>(bytes[3]) == 4U)
                || (static_cast<unsigned char>(bytes[2]) == 5U && static_cast<unsigned char>(bytes[3]) == 6U)
                || (static_cast<unsigned char>(bytes[2]) == 7U && static_cast<unsigned char>(bytes[3]) == 8U)) };
        if (!valid_mp4 && !valid_npz)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni " + std::string{ operation } + " " + std::string{ label } + " does not have the expected "
                + (npz_archive ? "NPZ/ZIP" : "MP4") + " signature" });
        return bytes;
    }

    bool IsNonEmptyString(const nlohmann::json& value)
    {
        return value.is_string() && !value.get_ref<const std::string&>().empty();
    }

    nlohmann::json BuildVideoSegmentationOptions(const Config& cfg)
    {
        nlohmann::json fields = cfg.llm.api_options.empty()
            ? nlohmann::json::object() : llm::internal::ParseGenerationJson(cfg.llm.api_options);
        static const boost::container::flat_set<std::string_view> allowed_fields{ "prompt", "prompts", "mask_video", "model" };
        if (!fields.is_object())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video segmentation request options must be a JSON object" });
        for (const auto& [name, value] : fields.items())
        {
            if (!allowed_fields.contains(name))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video segmentation contains an unsupported request field" });
            if (name == "prompt" && !value.is_string())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video segmentation prompt must be a string" });
            if (name == "prompts" && (!value.is_array()
                || !std::all_of(value.begin(), value.end(), IsNonEmptyString)))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video segmentation prompts must be an array of non-empty strings" });
            if (name == "mask_video" && !value.is_boolean())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video segmentation mask_video must be boolean" });
            if (name == "model" && !IsNonEmptyString(value))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video segmentation model must be a non-empty string" });
        }
        std::set<std::string> unique_prompts;
        if (fields.contains("prompt") && IsNonEmptyString(fields.at("prompt")))
            unique_prompts.insert(fields.at("prompt").get<std::string>());
        if (fields.contains("prompts"))
            for (const nlohmann::json& prompt : fields.at("prompts")) unique_prompts.insert(prompt.get<std::string>());
        if (unique_prompts.empty() || unique_prompts.size() > 16U)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video segmentation requires 1 to 16 distinct non-empty prompts" });
        if (!cfg.llm.model.empty()) fields["model"] = cfg.llm.model;
        return fields;
    }

    void ValidateVideoSegmentationResponse(const nlohmann::json& result, bool mask_video_requested)
    {
        if (!result.is_object() || !result.contains("created") || !result.at("created").is_number_integer()
            || !result.contains("model") || !IsNonEmptyString(result.at("model"))
            || !result.contains("width") || !result.at("width").is_number_integer() || result.at("width") <= 0
            || !result.contains("height") || !result.at("height").is_number_integer() || result.at("height") <= 0
            || !result.contains("num_frames") || !result.at("num_frames").is_number_integer()
            || result.at("num_frames") <= 0 || result.at("num_frames") > 2048
            || !result.contains("fps") || !result.at("fps").is_number()
            || !std::isfinite(result.at("fps").get<double>()) || result.at("fps") <= 0
            || !result.contains("objects") || !result.at("objects").is_array()
            || !result.contains("frames") || !result.at("frames").is_array())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video segmentation response requires valid model, dimensions, frame metadata, objects, and frames" });

        const std::uint64_t width{ result.at("width").get<std::uint64_t>() };
        const std::uint64_t height{ result.at("height").get<std::uint64_t>() };
        const std::uint64_t num_frames{ result.at("num_frames").get<std::uint64_t>() };
        if (height > std::numeric_limits<std::uint64_t>::max() / width
            || result.at("frames").size() != num_frames)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video segmentation dimensions and frame count are inconsistent" });
        const std::uint64_t pixel_count{ width * height };
        std::set<std::uint64_t> object_ids;
        for (const nlohmann::json& object : result.at("objects"))
        {
            if (!object.is_object() || !object.contains("id") || !object.at("id").is_number_integer()
                || object.at("id") < 0 || !IsNonEmptyString(object.value("prompt", nlohmann::json{}))
                || !object.contains("mask_video")
                || (!object.at("mask_video").is_null() && !object.at("mask_video").is_string()))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video segmentation objects require non-negative id, prompt, and optional mask_video" });
            const std::uint64_t id{ object.at("id").get<std::uint64_t>() };
            if (!object_ids.insert(id).second)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video segmentation object IDs must be unique" });
            if (mask_video_requested && !object.at("mask_video").is_string())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video segmentation mask_video request requires a mask video per object" });
            if (object.at("mask_video").is_string())
            {
                const auto& encoded{ object.at("mask_video").get_ref<const std::string&>() };
                if (!string_utils::IsBase64(encoded, 16U))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni segmentation mask_video must contain valid base64" });
                // Only the MP4 signature is needed here; the encoded response is retained.
                const std::string prefix{ string_utils::Base64Decode(std::string_view{ encoded }.substr(0, 16)) };
                if (prefix.size() < 12U || std::string_view{ prefix }.substr(4U, 4U) != "ftyp")
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni segmentation mask_video must decode to MP4 bytes" });
            }
        }

        std::vector<bool> frame_seen(static_cast<std::size_t>(num_frames));
        for (const nlohmann::json& frame : result.at("frames"))
        {
            if (!frame.is_object() || !frame.contains("frame_index") || !frame.at("frame_index").is_number_integer()
                || frame.at("frame_index") < 0 || frame.at("frame_index") >= num_frames
                || !frame.contains("instances") || !frame.at("instances").is_array())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni segmentation frames require a valid frame_index and instances array" });
            const std::size_t frame_index{ frame.at("frame_index").get<std::size_t>() };
            if (frame_seen[frame_index])
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni segmentation frame indices must be unique" });
            frame_seen[frame_index] = true;
            for (const nlohmann::json& instance : frame.at("instances"))
            {
                if (!instance.is_object() || !instance.contains("id") || !instance.at("id").is_number_integer()
                    || instance.at("id") < 0 || !instance.contains("score") || !instance.at("score").is_number()
                    || !std::isfinite(instance.at("score").get<double>()) || instance.at("score") < 0 || instance.at("score") > 1
                    || !instance.contains("box") || !instance.at("box").is_array() || instance.at("box").size() != 4U
                    || !instance.contains("mask") || !instance.at("mask").is_object())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni segmentation instances require id, score, box, and RLE mask" });
                const std::uint64_t id{ instance.at("id").get<std::uint64_t>() };
                const nlohmann::json& box{ instance.at("box") };
                if (!object_ids.contains(id)
                    || !std::all_of(box.begin(), box.end(), [](const nlohmann::json& coordinate)
                        { return coordinate.is_number() && std::isfinite(coordinate.get<double>()); })
                    || box.at(0).get<double>() < 0 || box.at(1).get<double>() < 0
                    || box.at(2).get<double>() > static_cast<double>(width)
                    || box.at(3).get<double>() > static_cast<double>(height)
                    || box.at(0).get<double>() > box.at(2).get<double>()
                    || box.at(1).get<double>() > box.at(3).get<double>())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni segmentation instance ID and box must match the video objects and dimensions" });
                const nlohmann::json& mask{ instance.at("mask") };
                if (!mask.contains("size") || !mask.at("size").is_array() || mask.at("size").size() != 2U
                    || mask.at("size").at(0) != result.at("height") || mask.at("size").at(1) != result.at("width")
                    || !mask.contains("counts") || !mask.at("counts").is_array())
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni segmentation RLE mask size and counts must match the video frame" });
                std::uint64_t covered_pixels{};
                for (const nlohmann::json& count : mask.at("counts"))
                {
                    if (!count.is_number_integer() || count < 0
                        || count.get<std::uint64_t>() > std::numeric_limits<std::uint64_t>::max() - covered_pixels)
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni segmentation RLE counts must be non-negative integers without overflow" });
                    covered_pixels += count.get<std::uint64_t>();
                }
                if (covered_pixels != pixel_count)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni segmentation RLE counts must cover every video frame pixel" });
            }
        }
    }

    nlohmann::json BuildVideoDepthOptions(const Config& cfg)
    {
        nlohmann::json fields = cfg.llm.api_options.empty()
            ? nlohmann::json::object() : llm::internal::ParseGenerationJson(cfg.llm.api_options);
        static const boost::container::flat_set<std::string_view> allowed_fields{
            "input_size", "max_res", "frame_stride", "colormap", "return_depth", "model" };
        if (!fields.is_object())
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video depth request options must be a JSON object" });
        for (const auto& [name, value] : fields.items())
        {
            if (!allowed_fields.contains(name))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video depth contains an unsupported request field" });
            if (name == "input_size" && (!value.is_number_integer() || value < 14 || value > 1022
                || value.get<std::int64_t>() % 14 != 0))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video depth input_size must be a multiple of 14 from 14 to 1022" });
            if (name == "max_res" && (!value.is_number_integer() || (value != -1 && value <= 0)))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video depth max_res must be a positive integer or -1" });
            if (name == "frame_stride" && (!value.is_number_integer() || value <= 0))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video depth frame_stride must be a positive integer" });
            if (name == "colormap" && (!value.is_string()
                || (value != "grayscale" && value != "inferno")))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video depth colormap must be grayscale or inferno" });
            if (name == "return_depth" && !value.is_boolean())
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video depth return_depth must be boolean" });
            if (name == "model" && !IsNonEmptyString(value))
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video depth model must be a non-empty string" });
        }
        if (!cfg.llm.model.empty()) fields["model"] = cfg.llm.model;
        return fields;
    }

    bool IsFiniteJsonNumber(const nlohmann::json& value)
    {
        return value.is_number() && std::isfinite(value.get<double>());
    }

    void ValidateVideoDepthResponse(const nlohmann::json& result, bool depth_requested,
        const nlohmann::json& fields)
    {
        if (!result.is_object() || !result.contains("created") || !result.at("created").is_number_integer()
            || !result.contains("model") || !IsNonEmptyString(result.at("model"))
            || !result.contains("width") || !result.at("width").is_number_integer() || result.at("width") <= 0
            || !result.contains("height") || !result.at("height").is_number_integer() || result.at("height") <= 0
            || !result.contains("num_frames") || !result.at("num_frames").is_number_integer()
            || result.at("num_frames") <= 0 || result.at("num_frames") > 2048
            || !result.contains("fps") || (!result.at("fps").is_null() && !IsFiniteJsonNumber(result.at("fps")))
            || (!result.at("fps").is_null() && result.at("fps") <= 0)
            || !result.contains("metric") || !result.at("metric").is_boolean()
            || (result.contains("inverse") && !result.at("inverse").is_boolean())
            || !result.contains("depth_min") || !IsFiniteJsonNumber(result.at("depth_min"))
            || !result.contains("depth_max") || !IsFiniteJsonNumber(result.at("depth_max"))
            || result.at("depth_min") > result.at("depth_max")
            || !result.contains("video") || !IsNonEmptyString(result.at("video"))
            || !result.contains("depth")
            || (!result.at("depth").is_null() && !IsNonEmptyString(result.at("depth")))
            || (depth_requested && !IsNonEmptyString(result.at("depth")))
            || (result.contains("cameras") && !result.at("cameras").is_null() && !result.at("cameras").is_object())
            || (result.contains("frame_indices") && !result.at("frame_indices").is_array())
            || (fields.contains("frame_stride") && !result.contains("frame_indices")))
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video depth response has an invalid metadata or media field" });

        const std::size_t num_frames{ result.at("num_frames").get<std::size_t>() };
        const nlohmann::json frame_indices = result.value("frame_indices", nlohmann::json::array());
        if (result.contains("frame_indices") && frame_indices.size() != num_frames)
            hermit::ThrowException(CommandLineException{} << error_info::Description{
                "vLLM-Omni video depth frame_indices must match num_frames" });
        std::int64_t previous_frame_index{ -1 };
        for (const nlohmann::json& frame_index : frame_indices)
        {
            if (!frame_index.is_number_integer() || frame_index < 0 || frame_index >= 2048
                || frame_index.get<std::int64_t>() <= previous_frame_index)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video depth frame_indices must be strictly increasing input indices below 2048" });
            previous_frame_index = frame_index.get<std::int64_t>();
        }
        if (fields.contains("frame_stride"))
        {
            const std::uint64_t frame_stride{ fields.at("frame_stride").get<std::uint64_t>() };
            for (std::size_t index{}; index < frame_indices.size(); ++index)
                if (index != 0U && (frame_stride > 2047U || index > 2047U / frame_stride))
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video depth frame_indices do not match the requested frame_stride" });
                else if (frame_indices.at(index).get<std::uint64_t>() != index * frame_stride)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video depth frame_indices do not match the requested frame_stride" });
        }

        if (result.contains("cameras") && result.at("cameras").is_object())
        {
            const nlohmann::json& cameras{ result.at("cameras") };
            if (!cameras.contains("convention") || !IsNonEmptyString(cameras.at("convention"))
                || !cameras.contains("intrinsics") || !cameras.at("intrinsics").is_array()
                || cameras.at("intrinsics").size() != num_frames
                || !cameras.contains("extrinsics") || !cameras.at("extrinsics").is_array()
                || cameras.at("extrinsics").size() != num_frames)
                hermit::ThrowException(CommandLineException{} << error_info::Description{
                    "vLLM-Omni video depth cameras require a convention and one intrinsics/extrinsics matrix per frame" });
            for (std::size_t index{}; index < num_frames; ++index)
            {
                const nlohmann::json& intrinsics{ cameras.at("intrinsics").at(index) };
                const nlohmann::json& extrinsics{ cameras.at("extrinsics").at(index) };
                if (!intrinsics.is_array() || intrinsics.size() != 3U
                    || !extrinsics.is_array() || extrinsics.size() != 3U)
                    hermit::ThrowException(CommandLineException{} << error_info::Description{
                        "vLLM-Omni video depth camera matrices must have three rows" });
                for (const nlohmann::json& row : intrinsics)
                    if (!row.is_array() || row.size() != 3U
                        || !std::all_of(row.begin(), row.end(), IsFiniteJsonNumber))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni video depth camera intrinsics must be finite 3x3 matrices" });
                for (const nlohmann::json& row : extrinsics)
                    if (!row.is_array() || row.size() != 4U
                        || !std::all_of(row.begin(), row.end(), IsFiniteJsonNumber))
                        hermit::ThrowException(CommandLineException{} << error_info::Description{
                            "vLLM-Omni video depth camera extrinsics must be finite 3x4 matrices" });
            }
        }
    }

}
