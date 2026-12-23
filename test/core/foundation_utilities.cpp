#include <filesystem>
#include <memory>
#include <optional>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "errors.hpp"
#include "log.hpp"
#include "runtime.hpp"
#include "stream_buffer_internal.hpp"
#include "thinking_descriptor_internal.hpp"
#include "string_utils.hpp"
#include "templates.hpp"
#include "value.hpp"
#include "uuid_internal.hpp"

TEST(uuid, canonical_validation_preserves_case_requirements)
{
    const std::string lower{ "01234567-89ab-cdef-0123-456789abcdef" };
    const std::string upper{ "01234567-89AB-CDEF-0123-456789ABCDEF" };
    EXPECT_TRUE(hermit::internal::IsCanonicalUuid(lower));
    EXPECT_TRUE(hermit::internal::IsCanonicalUuid(upper));
    EXPECT_TRUE(hermit::internal::IsCanonicalUuid(lower, true));
    EXPECT_FALSE(hermit::internal::IsCanonicalUuid(upper, true));
    for (std::size_t index{}; index < lower.size(); ++index)
    {
        std::string invalid{ lower };
        invalid[index] = '!';
        EXPECT_FALSE(hermit::internal::IsCanonicalUuid(invalid));
    }
    EXPECT_FALSE(hermit::internal::IsCanonicalUuid("{01234567-89ab-cdef-0123-456789abcdef}"));
    EXPECT_FALSE(hermit::internal::IsCanonicalUuid("0123456789abcdef0123456789abcdef"));
}

TEST(string_utils, filename_and_language_helpers)
{
    EXPECT_EQ(hermit::SanitizeAsFilename("a:b/c*?"), "abc");
    EXPECT_EQ(hermit::SanitizeAsFilename("..\\..\\secret"), "....secret");
    EXPECT_TRUE(hermit::SanitizeAsFilename("..").empty());
    EXPECT_EQ(hermit::SanitizeAsFilename(" \\/:*?\"<>|#{}\t"), "_");
    EXPECT_EQ(hermit::SanitizeAsFilename(std::string_view{ "a\0b", 3 }), std::string("a\0b", 3));
    EXPECT_EQ(hermit::LanguageIdentifierToExtension("cpp"), ".cpp");
    EXPECT_EQ(hermit::LanguageIdentifierToExtension("unknown-language"), "");
}

TEST(stream_buffer, consumes_frames_in_order_and_preserves_remainder)
{
    std::string buffer{ "one\n\ntwo\r\n\r\n\n\ntail" };
    std::vector<std::string> frames;
    hermit::llm::internal::ConsumeStreamFrames(buffer, [&](std::string_view frame)
    {
        frames.emplace_back(frame);
    }, true);
    EXPECT_EQ(frames, (std::vector<std::string>{ "one", "two", "" }));
    EXPECT_EQ(buffer, "tail");

    buffer = "first\n\nsecond\n\nrest";
    EXPECT_THROW(hermit::llm::internal::ConsumeStreamFrames(buffer, [](std::string_view frame)
    {
        if (frame == "second") throw std::runtime_error{ "test" };
    }), std::runtime_error);
    EXPECT_EQ(buffer, "second\n\nrest");
}

TEST(stream_buffer, consumes_lines_until_cancelled)
{
    std::string buffer{ "one\ntwo\nthree\npartial" };
    std::size_t scanned{};
    std::vector<std::string> lines;
    EXPECT_FALSE(hermit::llm::internal::ConsumeStreamLines(buffer, scanned, [&](std::string_view line)
    {
        lines.emplace_back(line);
        return line != "two\n";
    }));
    EXPECT_EQ(lines, (std::vector<std::string>{ "one\n", "two\n" }));
    EXPECT_EQ(buffer, "three\npartial");
    EXPECT_EQ(scanned, 0U);
}

TEST(stream_buffer, resumes_line_search_after_fragmented_input)
{
    std::string buffer;
    std::size_t scanned{};
    std::vector<std::string> lines;
    const auto consume = [&](std::string_view line)
    {
        lines.emplace_back(line);
        return true;
    };
    for (const char character : std::string{ "abc\ndef\nlast" })
    {
        buffer.push_back(character);
        EXPECT_TRUE(hermit::llm::internal::ConsumeStreamLines(buffer, scanned, consume));
        EXPECT_EQ(scanned, buffer.size());
    }
    EXPECT_EQ(lines, (std::vector<std::string>{ "abc\n", "def\n" }));
    EXPECT_EQ(buffer, "last");
}

TEST(stream_buffer, resumes_frame_search_across_split_delimiters)
{
    std::string buffer;
    std::size_t scanned{};
    std::vector<std::string> frames;
    for (const char character : std::string{ "one\r\n\r\ntwo\n\nthree\r\n\r\nrest" })
    {
        buffer.push_back(character);
        hermit::llm::internal::ConsumeStreamFrames(buffer, scanned, [&](std::string_view frame)
        {
            frames.emplace_back(frame);
        }, true);
    }
    EXPECT_EQ(frames, (std::vector<std::string>{ "one", "two", "three" }));
    EXPECT_EQ(buffer, "rest");
}

TEST(stream_buffer, normalizes_line_endings_like_repeated_replacement)
{
    for (const bool rescan : { false, true })
    {
        for (unsigned int bits{}; bits < 1024; ++bits)
        {
            std::string input;
            for (unsigned int index{}; index < 5; ++index)
                input += "\r\nx\n"[(bits >> (2U * index)) & 3U];
            std::string expected{ input };
            std::size_t position{};
            while ((position = expected.find("\r\n", position)) != std::string::npos)
            {
                expected.replace(position, 2, "\n");
                if (!rescan) ++position;
                else position = 0;
            }
            hermit::llm::internal::NormalizeStreamLineEndings(input, rescan);
            EXPECT_EQ(input, expected);
        }
    }
}

TEST(stream_buffer, feeds_bounded_chunks_and_stops_on_consumer_cancellation)
{
    using namespace hermit::llm::internal;
    std::string pending;
    std::size_t scanned{};
    const std::string line(9U * 1024U * 1024U, 'x');
    const std::string input{ line + "\n" + line + "\n" };
    std::size_t count{};
    EXPECT_TRUE(FeedStreamLines(pending, input, [&]
    {
        return ConsumeStreamLines(pending, scanned, [&](std::string_view record)
        {
            EXPECT_EQ(record.size(), line.size() + 1U);
            ++count;
            return true;
        });
    }));
    EXPECT_EQ(count, 2U);
    EXPECT_TRUE(pending.empty());
    EXPECT_FALSE(FeedStreamLines(pending, input, [] { return false; }));
    EXPECT_LE(pending.size(), kMaxPendingEventBytes);
}

TEST(stream_buffer, normalizes_appended_chunks_like_the_complete_buffer)
{
    for (unsigned int bits{}; bits < 1024; ++bits)
    {
        std::string expected;
        std::string actual;
        for (unsigned int index{}; index < 5; ++index)
        {
            const char character{ "\r\nxy"[(bits >> (2U * index)) & 3U] };
            expected.push_back(character);
            const std::size_t previous_size{ actual.size() };
            actual.push_back(character);
            hermit::llm::internal::NormalizeStreamLineEndings(expected, true);
            hermit::llm::internal::NormalizeAppendedStreamLineEndings(actual, previous_size);
            EXPECT_EQ(actual, expected);
        }
    }
}

TEST(stream_buffer, resumes_normalized_frame_search_after_cr_runs)
{
    const auto verify = [](const std::string& input)
    {
        std::string expected;
        std::string actual;
        std::size_t scanned{};
        std::vector<std::string> expected_frames;
        std::vector<std::string> actual_frames;
        for (const char character : input)
        {
            expected.push_back(character);
            hermit::llm::internal::NormalizeStreamLineEndings(expected, true);
            hermit::llm::internal::ConsumeStreamFrames(expected, [&](std::string_view frame)
            {
                expected_frames.emplace_back(frame);
            });
            const std::size_t previous_size{ actual.size() };
            actual.push_back(character);
            hermit::llm::internal::NormalizeAppendedStreamLineEndings(actual, previous_size, &scanned);
            hermit::llm::internal::ConsumeStreamFrames(actual, scanned, [&](std::string_view frame)
            {
                actual_frames.emplace_back(frame);
            });
            EXPECT_EQ(actual, expected);
            EXPECT_EQ(actual_frames, expected_frames);
        }
    };
    verify("first\n\r\r\r\r\r\r\nsecond\r\n\r\nlast");
    for (unsigned int bits{}; bits < 4096; ++bits)
    {
        std::string input;
        for (unsigned int index{}; index < 6; ++index)
            input += "\r\nxy"[(bits >> (2U * index)) & 3U];
        verify(input);
    }
}

TEST(stream_buffer, resumes_single_pass_normalization_without_changing_frames)
{
    const auto verify = [](const std::string& input)
    {
        std::string expected;
        std::string actual;
        std::size_t scanned{};
        std::size_t next_normalize{};
        std::vector<std::string> expected_frames;
        std::vector<std::string> actual_frames;
        for (const char character : input)
        {
            expected.push_back(character);
            hermit::llm::internal::NormalizeStreamLineEndings(expected, false);
            hermit::llm::internal::ConsumeStreamFrames(expected, [&](std::string_view frame)
            {
                expected_frames.emplace_back(frame);
            });
            const std::size_t previous_size{ actual.size() };
            actual.push_back(character);
            hermit::llm::internal::NormalizeAppendedStreamLineEndingsOnce(actual, previous_size, next_normalize, scanned);
            const std::size_t normalized_size{ actual.size() };
            hermit::llm::internal::ConsumeStreamFrames(actual, scanned, [&](std::string_view frame)
            {
                actual_frames.emplace_back(frame);
            });
            hermit::llm::internal::AdjustStreamSearchAfterConsumption(next_normalize, normalized_size, actual.size());
            EXPECT_EQ(actual, expected);
            EXPECT_EQ(actual_frames, expected_frames);
        }
    };
    verify("first\r\r\r\r\n\nsecond\r\n\r\nlast");
    for (unsigned int bits{}; bits < 4096; ++bits)
    {
        std::string input;
        for (unsigned int index{}; index < 6; ++index)
            input += "\r\nxy"[(bits >> (2U * index)) & 3U];
        verify(input);
    }
}

TEST(thinking_descriptor, validates_distinct_values_and_default)
{
    using hermit::llm::internal::IsOllamaThinkingDescriptor;
    EXPECT_TRUE(IsOllamaThinkingDescriptor(nlohmann::json::parse(
        R"({"values":[false,true,"low","high"],"default":"low"})")));
    EXPECT_FALSE(IsOllamaThinkingDescriptor(nlohmann::json::parse(
        R"({"values":[false,"low",false],"default":false})")));
    EXPECT_FALSE(IsOllamaThinkingDescriptor(nlohmann::json::parse(
        R"({"values":["low","low"],"default":"low"})")));
    EXPECT_FALSE(IsOllamaThinkingDescriptor(nlohmann::json::parse(
        R"({"values":[true,""],"default":true})")));
    EXPECT_FALSE(IsOllamaThinkingDescriptor(nlohmann::json::parse(
        R"({"values":[true],"default":"true"})")));
}

TEST(log, writes_to_injected_stream_factory)
{
    const std::filesystem::path requested_path{ "memory-log/test.log" };
    std::filesystem::path captured_path;
    const std::shared_ptr<std::ostringstream> stream{ std::make_shared<std::ostringstream>() };
    const std::shared_ptr<std::ostream> created_stream{ hermit::log::CreateStream(requested_path,
        [&captured_path, stream](const std::filesystem::path& path)
    {
        captured_path = path;
        return stream;
    }) };
    *created_stream << "injected log output";

    EXPECT_EQ(captured_path, requested_path);
    EXPECT_EQ(created_stream, stream);
    EXPECT_EQ(stream->str(), "injected log output");
    EXPECT_THROW(hermit::log::CreateStream(requested_path,
        [](const std::filesystem::path&) -> std::shared_ptr<std::ostream>
        {
            throw std::runtime_error{ "injected stream factory failure" };
        }), std::runtime_error);
}

TEST(value, conversion)
{
    EXPECT_EQ(hermit::ValueToString(hermit::Value{ 42 }), "42");
    EXPECT_EQ(hermit::ValueToString(hermit::Value{ true }), "1");
    EXPECT_EQ(hermit::ValueToString(hermit::Value{ std::string{"hello"} }), "hello");
    EXPECT_EQ(hermit::GetOptional<int>(hermit::Value{ 7 }), std::optional<int>{ 7 });
    EXPECT_FALSE(hermit::GetOptional<int>(hermit::Value{ std::string{"x"} }).has_value());
}

TEST(string_utils, encoding_and_escaping)
{
    const std::string encoded{ hermit::string_utils::Base64Encode("hello") };
    EXPECT_EQ(encoded, "aGVsbG8=");
    EXPECT_EQ(hermit::string_utils::Base64Decode(encoded), "hello");
    EXPECT_TRUE(hermit::string_utils::IsBase64(encoded, 4));
    EXPECT_TRUE(hermit::string_utils::IsBase64("AQIDBA==", 4));
    EXPECT_TRUE(hermit::string_utils::IsBase64(encoded, encoded.size()));
    EXPECT_FALSE(hermit::string_utils::IsBase64(encoded, encoded.size() + 1));
    EXPECT_FALSE(hermit::string_utils::IsBase64("aGVsbG8!", 4));
    EXPECT_FALSE(hermit::string_utils::IsBase64("AA=A", 4));
    EXPECT_THROW(hermit::string_utils::Base64Decode("!!!!"), std::exception);
    EXPECT_EQ(hermit::string_utils::JsonEscapeString("a\"b\n"), "a\\\"b\\n");
    EXPECT_EQ(hermit::string_utils::UnescapeString("a\\n"), "a\n");
}

TEST(string_utils, json_escape_preserves_plain_and_binary_input)
{
    using hermit::string_utils::JsonEscapeString;
    EXPECT_EQ(JsonEscapeString(""), "");
    EXPECT_EQ(JsonEscapeString("plain text"), "plain text");
    EXPECT_EQ(JsonEscapeString(std::string_view{ "a\0b", 3 }), "a\\u0000b");
    EXPECT_EQ(JsonEscapeString("\\\\"), "\\\\\\\\");
    EXPECT_EQ(JsonEscapeString(std::string_view{ "\x01\x0b\x1f", 3 }), "\\u0001\\u000b\\u001f");
    EXPECT_EQ(JsonEscapeString(std::string_view{ "\xff", 1 }), std::string("\xff", 1));
    std::string bytes;
    for (int i = 0; i < 128; ++i) bytes.push_back(static_cast<char>(i));
    const auto quoted{ nlohmann::json(bytes).dump() };
    EXPECT_EQ(JsonEscapeString(bytes), quoted.substr(1, quoted.size() - 2));
}

TEST(string_utils, base64_alphabet_is_ascii_and_padding_is_terminal)
{
    using hermit::string_utils::IsBase64;
    EXPECT_TRUE(IsBase64("AZaz09+/", 4));
    EXPECT_TRUE(IsBase64("AA==", 4));
    EXPECT_TRUE(IsBase64("AAA=", 4));
    EXPECT_FALSE(IsBase64("=AAA", 4));
    EXPECT_FALSE(IsBase64("A===", 4));
    EXPECT_FALSE(IsBase64("AA=A", 4));
    EXPECT_FALSE(IsBase64(std::string_view{ "\xE9" "AAA", 4 }, 4));
    EXPECT_FALSE(IsBase64(std::string_view{ "\0AAA", 4 }, 4));
}

TEST(string_utils, base64_round_trips_binary_at_padding_boundaries)
{
    for (std::size_t size = 0; size < 260; ++size)
    {
        SCOPED_TRACE(size);
        std::string bytes(size, '\0');
        for (std::size_t index = 0; index < size; ++index) bytes[index] = static_cast<char>(index);
        const auto encoded{ hermit::string_utils::Base64Encode(bytes) };
        EXPECT_EQ(encoded.size(), ((size + 2) / 3) * 4);
        EXPECT_EQ(hermit::string_utils::Base64Decode(encoded), bytes);
    }
    for (const std::string_view invalid : { "=", "====", "AA=A", "A===", "AAA!", "abc", "AA==AAAA" })
    {
        SCOPED_TRACE(invalid);
        EXPECT_FALSE(hermit::string_utils::IsBase64(invalid, 0));
        EXPECT_THROW(hermit::string_utils::Base64Decode(invalid), std::invalid_argument);
    }
}

TEST(string_utils, base64_round_trips_representative_binary_payload)
{
    std::string payload(8U * 1024U * 1024U + 1U, '\0');
    for (std::size_t index{}; index < payload.size(); ++index)
        payload[index] = static_cast<char>(index % 251U);
    const auto encoded{ hermit::string_utils::Base64Encode(payload) };
    EXPECT_EQ(encoded.size(), ((payload.size() + 2) / 3) * 4);
    EXPECT_TRUE(hermit::string_utils::Base64Decode(encoded) == payload);
}
