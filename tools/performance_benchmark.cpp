#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include <boost/container/flat_map.hpp>
#include <boost/container/flat_set.hpp>

#include "string_utils.hpp"
#include "json_object_keys_internal.hpp"
#include "config.hpp"
#include "filesystem.hpp"
#include "llm_api.hpp"
#include "llm_openpi_messagepack_internal.hpp"
#include "llm_video_types.hpp"
#include "lru.hpp"
#include "public_http_api.hpp"
#include "http_target_internal.hpp"
#include "stream_buffer_internal.hpp"

namespace
{
    struct AllocationStats
    {
        std::size_t count{}, live{}, peak{};
    };
    thread_local AllocationStats* tracked_allocations{};
}

namespace
{
    std::size_t allocation_count{};

    template<typename T>
    struct CountingAllocator
    {
        using value_type = T;
        CountingAllocator() = default;
        template<typename U> CountingAllocator(const CountingAllocator<U>&) {}
        T* allocate(std::size_t count)
        {
            ++allocation_count;
            T* result{ std::allocator<T>{}.allocate(count) };
            if (tracked_allocations)
            {
                ++tracked_allocations->count;
                tracked_allocations->live += count * sizeof(T);
                tracked_allocations->peak = std::max(tracked_allocations->peak, tracked_allocations->live);
            }
            return result;
        }
        void deallocate(T* pointer, std::size_t count)
        {
            if (tracked_allocations) tracked_allocations->live -= count * sizeof(T);
            std::allocator<T>{}.deallocate(pointer, count);
        }
        template<typename U> bool operator==(const CountingAllocator<U>&) const { return true; }
    };

    std::string ReferenceEscape(std::string_view input)
    {
        std::string result;
        result.reserve(input.size() + input.size() / 8);
        for (unsigned char c : input)
        {
            switch (c)
            {
            case '"': result.push_back('\\'); result.push_back('"'); break;
            case '\\': result += "\\\\"; break;
            case '\b': result += "\\b"; break;
            case '\f': result += "\\f"; break;
            case '\n': result += "\\n"; break;
            case '\r': result += "\\r"; break;
            case '\t': result += "\\t"; break;
            default:
                if (c < 32)
                {
                    char buffer[7];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned int>(c));
                    result.append(buffer, 6);
                }
                else result.push_back(static_cast<char>(c));
            }
        }
        return result;
    }

    template<typename Lookup>
    std::size_t MeasureLookup(std::string_view label, const std::vector<std::string>& queries, Lookup lookup)
    {
        std::vector<double> times;
        std::size_t checksum{};
        for (int round = 0; round < 12; ++round)
        {
            const auto start = std::chrono::steady_clock::now();
            for (int iteration = 0; iteration < 8192; ++iteration)
                for (const auto& query : queries) checksum += lookup(query);
            const auto end = std::chrono::steady_clock::now();
            if (round >= 2) times.push_back(std::chrono::duration<double, std::milli>(end - start).count());
        }
        std::sort(times.begin(), times.end());
        std::cout << label << " median_ms=" << (times[4] + times[5]) / 2
            << " range=" << times.front() << ".." << times.back() << " checksum=" << checksum << '\n';
        return checksum;
    }

    std::size_t OriginCount(const std::vector<std::string>& cli, const std::vector<std::string>& ini, bool indexed)
    {
        std::vector<std::pair<std::string, std::string>> origins;
        for (const auto& name : cli) origins.emplace_back(name, "cli");
        std::unordered_set<std::string_view> names;
        if (indexed)
            for (const auto& name : cli) names.insert(name);
        for (const auto& name : ini)
        {
            const bool present{ indexed ? !names.insert(name).second
                : std::any_of(origins.begin(), origins.end(), [&name](const auto& entry) { return entry.first == name; }) };
            if (!present) origins.emplace_back(name, "ini");
        }
        return origins.size();
    }

    template<typename Operation>
    void MeasurePayload(std::string_view label, Operation operation)
    {
        std::vector<double> times;
        std::size_t checksum{};
        checksum += operation();
        for (int round = 0; round < 7; ++round)
        {
            const auto start = std::chrono::steady_clock::now();
            for (int iteration = 0; iteration < 4; ++iteration) checksum += operation();
            const auto end = std::chrono::steady_clock::now();
            if (round >= 2) times.push_back(std::chrono::duration<double, std::milli>(end - start).count());
        }
        std::sort(times.begin(), times.end());
        std::cout << label << " median_ms=" << times[2]
            << " checksum=" << checksum << '\n';
    }

    void MeasureStringStorage(std::string_view input, bool move)
    {
        AllocationStats stats{};
        tracked_allocations = &stats;
        {
            using TrackedString = std::basic_string<char, std::char_traits<char>, CountingAllocator<char>>;
            TrackedString source{ input.data(), input.size() };
            TrackedString destination = move ? std::move(source) : source;
            if (std::string_view{ destination.data(), destination.size() } != input) std::abort();
        }
        tracked_allocations = nullptr;
        std::cout << (move ? "string move" : "string copy") << " size=" << input.size()
            << " allocations=" << stats.count << " peak_payload_bytes=" << stats.peak << '\n';
    }

    void MeasureJsonStorage(std::string_view input, bool move)
    {
        using TrackedString = std::basic_string<char, std::char_traits<char>, CountingAllocator<char>>;
        using TrackedJson = nlohmann::basic_json<std::map, std::vector, TrackedString>;
        AllocationStats stats{};
        tracked_allocations = &stats;
        {
            TrackedString source{ input.data(), input.size() };
            TrackedJson output;
            if (move)
            {
                output = TrackedJson::object();
                output["data"] = std::move(source);
            }
            else output = TrackedJson::object({ { "data", source } });
            const auto& value{ output.at("data").get_ref<const TrackedString&>() };
            if (std::string_view{ value.data(), value.size() } != input) std::abort();
        }
        tracked_allocations = nullptr;
        std::cout << (move ? "json move" : "json initializer") << " size=" << input.size()
            << " string_allocations=" << stats.count << " peak_string_bytes=" << stats.peak << '\n';
    }

    void MeasureRequestStorage(std::string_view input, bool move)
    {
        using TrackedString = std::basic_string<char, std::char_traits<char>, CountingAllocator<char>>;
        using TrackedJson = nlohmann::basic_json<std::map, std::vector, TrackedString>;
        AllocationStats stats{};
        tracked_allocations = &stats;
        {
            TrackedJson document = TrackedJson::object();
            document["requests"] = TrackedJson::array();
            document["requests"].push_back(TrackedJson::object());
            document["requests"][0]["data"] = TrackedString{ input.data(), input.size() };
            auto& source{ document.at("requests").at(0) };
            TrackedJson request = move ? std::move(source) : source;
            const auto& value{ request.at("data").get_ref<const TrackedString&>() };
            if (std::string_view{ value.data(), value.size() } != input) std::abort();
        }
        tracked_allocations = nullptr;
        std::cout << (move ? "request move" : "request copy") << " size=" << input.size()
            << " string_allocations=" << stats.count << " peak_string_bytes=" << stats.peak << '\n';
    }

    void MeasureMediaPayloads(std::size_t size, const std::string& label)
    {
        const std::string payload(size, 'x');
        for (const bool move : { false, true })
        {
            MeasurePayload(label + (move ? " request move" : " request copy"), [&]
            {
                nlohmann::json document = nlohmann::json::object();
                document["requests"] = nlohmann::json::array();
                document["requests"].push_back(nlohmann::json::object({ { "data", payload } }));
                auto& source{ document.at("requests").at(0) };
                nlohmann::json request = move ? std::move(source) : source;
                const auto& data{ request.at("data").get_ref<const std::string&>() };
                if (data != payload) std::abort();
                return data.size();
            });
        }
        const std::string encoded{ hermit::string_utils::Base64Encode(payload) };
        MeasurePayload(label + " openpi base64 reference", [&]
        {
            const std::string decoded{ hermit::string_utils::Base64Decode(encoded) };
            if (hermit::string_utils::Base64Encode(decoded) != encoded) std::abort();
            const std::vector<std::uint8_t> bytes(decoded.begin(), decoded.end());
            if (bytes.size() != size || std::string_view{ reinterpret_cast<const char*>(bytes.data()), bytes.size() } != payload)
                std::abort();
            return bytes.size();
        });
        MeasurePayload(label + " openpi base64 direct", [&]
        {
            const auto bytes{ hermit::llm::internal::DecodeOpenPiBase64(encoded, size) };
            const std::size_t tail_size{ bytes.size() % 3U == 0U ? 3U : bytes.size() % 3U };
            const std::string_view tail{ reinterpret_cast<const char*>(bytes.data() + bytes.size() - tail_size), tail_size };
            if (hermit::string_utils::Base64Encode(tail) != std::string_view{ encoded }.substr(encoded.size() - 4U))
                std::abort();
            if (bytes.size() != size || std::string_view{ reinterpret_cast<const char*>(bytes.data()), bytes.size() } != payload)
                std::abort();
            return bytes.size();
        });
        nlohmann::json binary = nlohmann::json::binary(
            std::vector<std::uint8_t>(payload.begin(), payload.end()));
        const auto packed{ hermit::llm::internal::EncodeOpenPiMessage(binary) };
        const std::string_view message{ reinterpret_cast<const char*>(packed.data()), packed.size() };
        MeasurePayload(label + " openpi encode", [&]
        {
            return hermit::llm::internal::EncodeOpenPiMessage(binary).size();
        });
        MeasurePayload(label + " openpi decode", [&]
        {
            const auto decoded = hermit::llm::internal::DecodeOpenPiMessage(message);
            if (decoded.get_binary().size() != size) std::abort();
            return decoded.get_binary().size();
        });

        hermit::Config cfg;
        cfg.llm.video_file = "video.mp4";
        cfg.llm.api_options = R"({"frames":[{"frame_index":0,"instances":[{"id":7,"box":[1,2,8,9]}]}]})";
        const hermit::filesystem::FileReader reader{ [&](const auto&, auto) { return payload; } };
        struct RequestCaptured {};
        std::size_t request_size{};
        const hermit::public_api::HttpExecutor executor{ [&](const auto& request)
            -> hermit::public_api::HttpResponseData
        {
            if (request.body.find(payload) == std::string::npos) std::abort();
            request_size = request.body.size();
            throw RequestCaptured{};
        } };
        MeasurePayload(label + " video bodies multipart", [&]
        {
            try { static_cast<void>(hermit::llm::EstimateVllmOmniVideoBodies(cfg, executor, reader)); }
            catch (const RequestCaptured&) { return request_size; }
            std::abort();
        });
    }
}

int main(int argc, char** argv)
{
    const std::string_view group{ argc == 1 ? "all" : argv[1] };
    if (argc > 2 || (group != "all" && group != "media" && group != "escape" && group != "lookup" && group != "transport")) return 2;
    if (group == "all" || group == "transport")
    {
        const std::array<std::string_view, 5> targets{
            "/models", "/v1/models?limit=20", "/files/a%20b", "/files/%252e%252e/secret", "/files/%00" };
        const std::array<bool, 5> expected{ true, true, true, false, false };
        for (std::size_t i{}; i < targets.size(); ++i)
            if (hermit::internal::IsSafeLocalHttpTarget(targets[i]) != expected[i]) return 1;
        MeasurePayload("local target validation", [&]
        {
            std::size_t count{};
            for (int i{}; i < 1000; ++i)
                for (auto target : targets) count += hermit::internal::IsSafeLocalHttpTarget(target);
            return count;
        });
        for (const std::size_t chunk_size : { 1U, 64U, 4096U })
        {
            std::string input;
            for (int i{}; i < 1024; ++i) input += "data: hello\r\n\r\n";
            MeasurePayload("stream chunk " + std::to_string(chunk_size), [&]
            {
                std::string pending;
                std::size_t scanned{}, count{};
                for (std::size_t offset{}; offset < input.size(); offset += chunk_size)
                {
                    hermit::llm::internal::FeedStreamChunks(pending,
                        std::string_view{ input }.substr(offset, chunk_size), [&](std::size_t previous)
                    {
                        hermit::llm::internal::NormalizeAppendedStreamLineEndings(pending, previous, &scanned);
                        hermit::llm::internal::ConsumeStreamFrames(pending, scanned, [&](std::string_view frame)
                        {
                            if (frame != "data: hello") std::abort();
                            ++count;
                        });
                        return true;
                    });
                }
                if (count != 1024 || !pending.empty()) std::abort();
                return count;
            });
        }
    }
    if (group == "all" || group == "media")
    {
        for (const std::size_t size : { 64U, 4U * 1024U * 1024U })
        {
            const std::string json = "{\"data\":\"" + std::string(size, 'x') + "\"}";
            const std::string_view view{ json };
            const std::string label{ size == 64 ? "small" : "large" };
            MeasureMediaPayloads(size, label);
            MeasurePayload(label + " parse copy", [&] { return hermit::internal::ParseJsonWithUniqueKeys(std::string{ view }).at("data").get_ref<const std::string&>().size(); });
            MeasurePayload(label + " parse view", [&] { return hermit::internal::ParseJsonWithUniqueKeys(view).at("data").get_ref<const std::string&>().size(); });
            const std::string payload(size, 'x');
            MeasureStringStorage(payload, false);
            MeasureStringStorage(payload, true);
            MeasureJsonStorage(payload, false);
            MeasureJsonStorage(payload, true);
            MeasureRequestStorage(payload, false);
            MeasureRequestStorage(payload, true);
            MeasurePayload(label + " json initializer", [&]
            {
                std::string value{ payload };
                const nlohmann::json output = nlohmann::json::object({ { "data", value } });
                return output.at("data").get_ref<const std::string&>().size();
            });
            MeasurePayload(label + " json move", [&]
            {
                std::string value{ payload };
                nlohmann::json output = nlohmann::json::object();
                output["data"] = std::move(value);
                return output.at("data").get_ref<const std::string&>().size();
            });
        }
    }
    if (group == "all" || group == "escape")
    {
        for (const std::string input : { std::string(65536, 'a'), std::string(65536, '"'), std::string(65536, '\x01') })
        {
            if (ReferenceEscape(input) != hermit::string_utils::JsonEscapeString(input)) return 1;
            for (bool optimized : { false, true })
            {
                std::vector<double> times;
                std::size_t checksum{};
                for (int round = 0; round < 12; ++round)
                {
                    const auto start = std::chrono::steady_clock::now();
                    for (int i = 0; i < 256; ++i)
                        checksum += (optimized ? hermit::string_utils::JsonEscapeString(input) : ReferenceEscape(input)).size();
                    const auto end = std::chrono::steady_clock::now();
                    if (round >= 2) times.push_back(std::chrono::duration<double, std::milli>(end - start).count());
                }
                std::sort(times.begin(), times.end());
                std::cout << (input.front() == 'a' ? "plain" : input.front() == '"' ? "escaped" : "control")
                    << (optimized ? " current " : " baseline ")
                    << "median_ms=" << (times[4] + times[5]) / 2 << " range=" << times.front() << ".." << times.back()
                    << " checksum=" << checksum << '\n';
            }
        }
    }
    if (group == "all" || group == "lookup")
    {
        const std::vector<std::string> queries{ "info", "model", "max-context-length", "soft-prompt", "version", "missing" };
        const std::map<std::string, std::string> tree{
            { "info", "/api/extra/version" }, { "model", "/api/v1/model" },
            { "max-length", "/api/v1/config/max_length" }, { "max-context-length", "/api/v1/config/max_context_length" },
            { "soft-prompt", "/api/v1/config/soft_prompt" }, { "soft-prompts-list", "/api/v1/config/soft_prompts_list" },
            { "version", "/api/v1/info/version" }, { "true-max-context-length", "/api/extra/true_max_context_length" },
            { "performance", "/api/extra/perf" }, { "preloadstory", "/api/extra/preloadstory" } };
        const boost::container::flat_map<std::string_view, std::string_view> flat{
            { "info", "/api/extra/version" }, { "model", "/api/v1/model" },
            { "max-length", "/api/v1/config/max_length" }, { "max-context-length", "/api/v1/config/max_context_length" },
            { "soft-prompt", "/api/v1/config/soft_prompt" }, { "soft-prompts-list", "/api/v1/config/soft_prompts_list" },
            { "version", "/api/v1/info/version" }, { "true-max-context-length", "/api/extra/true_max_context_length" },
            { "performance", "/api/extra/perf" }, { "preloadstory", "/api/extra/preloadstory" } };
        const auto tree_sum{ MeasureLookup("route tree", queries, [&tree](const auto& key) { return tree.contains(key); }) };
        const auto flat_sum{ MeasureLookup("route flat", queries, [&flat](const auto& key) { return flat.contains(key); }) };
        if (tree_sum != flat_sum) return 1;
        const std::set<std::string> fields{ "input_size", "max_res", "frame_stride", "colormap", "return_depth", "model" };
        const boost::container::flat_set<std::string_view> flat_fields{ "input_size", "max_res", "frame_stride", "colormap", "return_depth", "model" };
        const std::vector<std::string> field_queries{ "input_size", "max_res", "frame_stride", "model", "missing" };
        const auto field_sum{ MeasureLookup("field tree", field_queries, [&fields](const auto& key) { return fields.contains(key); }) };
        const auto flat_field_sum{ MeasureLookup("field flat", field_queries, [&flat_fields](const auto& key) { return flat_fields.contains(key); }) };
        if (field_sum != flat_field_sum) return 1;
        const std::array<std::string_view, 6> fixed_fields{
            "input_size", "max_res", "frame_stride", "colormap", "return_depth", "model" };
        const auto fixed_sum{ MeasureLookup("field array", field_queries, [&fixed_fields](const auto& key)
        {
            return std::find(fixed_fields.begin(), fixed_fields.end(), std::string_view{ key }) != fixed_fields.end();
        }) };
        if (field_sum != fixed_sum) return 1;
        const nlohmann::json fields_json = nlohmann::json::object({ { "model", "m" }, { "max_res", 32 } });
        const auto contains_sum{ MeasureLookup("json contains and at", field_queries, [&fields_json](const auto& key)
        {
            return fields_json.contains(key) && fields_json.at(key).is_string();
        }) };
        const auto find_sum{ MeasureLookup("json find", field_queries, [&fields_json](const auto& key)
        {
            const auto field{ fields_json.find(key) };
            return field != fields_json.end() && field->is_string();
        }) };
        if (contains_sum != find_sum) return 1;
        for (const std::size_t count : { 100U, 1200U })
        {
            std::vector<std::string> keys;
            for (std::size_t index{}; index < count; ++index) keys.push_back("key-" + std::to_string(index));
            MeasurePayload("lru cycle " + std::to_string(count), [&]
            {
                std::size_t calls{};
                hermit::LruCache<1000> cache{ [&calls](std::string_view) { ++calls; return 1; } };
                std::size_t sum{};
                for (int pass{}; pass < 2; ++pass)
                    for (const auto& key : keys) sum += cache.GetTokens(key);
                if (sum != 2U * count || calls != (count <= 1000U ? count : 2U * count)) std::abort();
                return sum;
            });
        }
        using Key = std::string_view;
        allocation_count = 0;
        {
            const std::map<Key, Key, std::less<Key>, CountingAllocator<std::pair<const Key, Key>>> measured(tree.begin(), tree.end());
            std::cout << "route tree allocations=" << allocation_count << " size=" << measured.size() << '\n';
        }
        allocation_count = 0;
        {
            const boost::container::flat_map<Key, Key, std::less<Key>, CountingAllocator<std::pair<Key, Key>>> measured(flat.begin(), flat.end());
            std::cout << "route flat allocations=" << allocation_count << " size=" << measured.size() << '\n';
        }
        allocation_count = 0;
        {
            const std::set<Key, std::less<Key>, CountingAllocator<Key>> measured(fields.begin(), fields.end());
            std::cout << "field tree allocations=" << allocation_count << " size=" << measured.size() << '\n';
        }
        allocation_count = 0;
        {
            const boost::container::flat_set<Key, std::less<Key>, CountingAllocator<Key>> measured(flat_fields.begin(), flat_fields.end());
            std::cout << "field flat allocations=" << allocation_count << " size=" << measured.size() << '\n';
        }
        for (int count : { 8, 100 })
        {
            std::vector<std::string> cli, ini;
            for (int i = 0; i < count; ++i)
            {
                cli.push_back("option-" + std::to_string(i));
                ini.push_back("option-" + std::to_string(i + count / 2));
            }
            if (OriginCount(cli, ini, false) != OriginCount(cli, ini, true)) return 1;
            const std::vector<std::string> rounds{ "run" };
            MeasureLookup("origins linear " + std::to_string(count), rounds,
                [&](const auto&) { return OriginCount(cli, ini, false); });
            MeasureLookup("origins indexed " + std::to_string(count), rounds,
                [&](const auto&) { return OriginCount(cli, ini, true); });
        }
    }
}
