#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <boost/any.hpp>

namespace boost::program_options
{
    void validate(boost::any&, const std::vector<std::string>&, std::uint64_t*, int);
}

#include <boost/program_options.hpp>

#include "command_line_llamacpp_session_options_internal.hpp"
#include "config.hpp"

namespace boost::program_options
{
    void validate(boost::any& value, const std::vector<std::string>& tokens, std::uint64_t*, int)
    {
        validators::check_first_occurrence(value);
        const std::string& token{ validators::get_single_string(tokens) };
        if (token.empty()) throw invalid_option_value(token);

        std::uint64_t parsed{};
        const std::size_t first_digit{ token.front() == '+' ? 1U : 0U };
        if (first_digit == token.size()) throw invalid_option_value(token);
        for (std::size_t index{ first_digit }; index < token.size(); ++index)
        {
            const char character{ token[index] };
            if (character < '0' || character > '9') throw invalid_option_value(token);
            const std::uint64_t digit{ static_cast<std::uint64_t>(character - '0') };
            if (parsed > (std::numeric_limits<std::uint64_t>::max() - digit) / 10U)
                throw invalid_option_value(token);
            parsed = parsed * 10U + digit;
        }
        value = parsed;
    }
}

namespace hermit
{
    namespace command_line
    {
        namespace detail
        {
            void AddLlamaCppSessionOptions(Config& cfg, std::string_view command, std::string_view action,
                std::string_view backend, bool all_options, boost::program_options::options_description& target)
            {
                namespace po = boost::program_options;

                po::options_description slot_id_options("llama.cpp slot cache selection");
                slot_id_options.add_options()
                    ("llama-cpp-slot-id", po::value(&cfg.llama_cpp.slot_id)->default_value(-1),
                        "Non-negative llama.cpp server slot ID; required for slot-cache save, restore, and erase");

                po::options_description slot_file_options("llama.cpp slot cache file");
                slot_file_options.add_options()
                    ("llama-cpp-slot-cache-file", po::value(&cfg.llama_cpp.slot_cache_file)->default_value(""), "llama.cpp server-side slot-cache filename for save/restore");

                po::options_description slot_status_options("llama.cpp slot availability");
                slot_status_options.add_options()
                    ("llama-cpp-fail-on-no-slot", po::bool_switch(&cfg.llama_cpp.fail_on_no_slot),
                        "Return HTTP 503 from GET /slots when no slot is available");

                po::options_description stream_options("llama.cpp stream session");
                stream_options.add_options()
                ("llama-cpp-conversation-id", po::value(&cfg.llama_cpp.conversation_id)->default_value(""),
                    "llama.cpp resumable stream conversation ID (treat as secret on shared servers)");

                po::options_description stream_offset_options("llama.cpp stream resume");
                stream_offset_options.add_options()
                    ("llama-cpp-stream-offset", po::value(&cfg.llama_cpp.stream_offset)->default_value(0),
                        "llama.cpp resumable stream byte offset");

                po::options_description realtime_options("llama.cpp realtime audio");
                realtime_options.add_options()
                    ("llama-cpp-realtime-sample-rate", po::value(&cfg.llama_cpp.realtime_sample_rate)->default_value(0), "Realtime PCM16 mono audio sample rate");

                if (all_options)
                {
                    target.add(slot_id_options).add(slot_file_options).add(slot_status_options)
                        .add(stream_options).add(stream_offset_options).add(realtime_options);
                    return;
                }

                if (backend == "llama-cpp")
                {
                    if ((command == "completion" && action == "create")
                        || (command == "server" && action == "tools-call")
                        || (command == "stream-session" && (action == "resume" || action == "cancel")))
                        target.add(stream_options);
                    if (command == "slot-cache") target.add(slot_id_options);
                    if (command == "server" && action == "slots") target.add(slot_status_options);
                    if (command == "slot-cache" && (action == "save" || action == "restore")) target.add(slot_file_options);
                    if (command == "stream-session" && action == "resume") target.add(stream_offset_options);
                }
                if (backend == "llama-cpp" && command == "speech" && action == "realtime-transcribe")
                    target.add(realtime_options);
            }
        }
    }
}
