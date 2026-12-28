#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

#include <boost/archive/iterators/base64_from_binary.hpp>
#include <boost/archive/iterators/transform_width.hpp>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include <hermit/library.hpp>

namespace
{
    std::string JsonString(std::string_view value)
    {
        constexpr char hex[]{ "0123456789abcdef" };
        std::string result{ "\"" };
        for (unsigned char c : value)
        {
            if (c == '"' || c == '\\') { result += '\\'; result += static_cast<char>(c); }
            else if (c < 0x20) { result += "\\u00"; result += hex[c >> 4]; result += hex[c & 15]; }
            else result += static_cast<char>(c);
        }
        return result + '"';
    }

    std::string ReadRequest(const std::filesystem::path& path, unsigned long line)
    {
        std::ifstream input{ path, std::ios::binary };
        if (!input) throw std::runtime_error{ "Cannot open request file" };
        std::string request;
        for (unsigned long i = 0; i < line; ++i)
            if (!std::getline(input, request)) throw std::runtime_error{ "Request line not found" };
        if (!request.empty() && request.back() == '\r') request.pop_back();
        const auto end{ request.find_last_not_of(" \t\r\n") };
        if (end == std::string::npos || request[end] != '}' || request[request.find_first_not_of(" \t\r\n")] != '{')
            throw std::runtime_error{ "Expected a JSON object" };
        request.erase(end);
        return request;
    }

    std::string EncodeFile(const std::filesystem::path& path)
    {
        std::ifstream input{ path, std::ios::binary };
        if (!input) throw std::runtime_error{ "Cannot open input file" };
        const std::string bytes{ std::istreambuf_iterator<char>{ input }, {} };
        if (input.bad() || bytes.empty()) throw std::runtime_error{ "Cannot read input file" };
        using namespace boost::archive::iterators;
        using Iterator = base64_from_binary<transform_width<std::string_view::const_iterator, 6, 8>, char>;
        std::string encoded;
        const std::size_t groups{ bytes.size() / 3 + (bytes.size() % 3 != 0) };
        if (groups > encoded.max_size() / 4) throw std::length_error{ "Input file too large" };
        encoded.reserve(groups * 4);
        const std::string_view input_bytes{ bytes };
        const std::size_t complete_bytes{ bytes.size() - bytes.size() % 3 };
        encoded.append(Iterator{ input_bytes.begin() }, Iterator{ input_bytes.begin() + complete_bytes });
        if (complete_bytes != bytes.size())
        {
            std::array<char, 3> tail{};
            const std::size_t remaining{ bytes.size() - complete_bytes };
            std::copy_n(input_bytes.begin() + complete_bytes, remaining, tail.begin());
            const std::string_view tail_view{ tail.data(), tail.size() };
            encoded.append(Iterator{ tail_view.begin() }, Iterator{ tail_view.end() });
            std::fill(encoded.end() - static_cast<std::ptrdiff_t>(3 - remaining), encoded.end(), '=');
        }
        return encoded;
    }
}

int main(int argc, char** argv)
{
    if (argc < 4)
    {
        std::cerr << "Usage: hermit_execute <dll> <requests.jsonl> <line> [--host H] [--port P] "
            "[--key-env NAME] [--file NAME=PATH] [--stream] [--discard-chunks] [--cancel] [--json-lines] [--output FILE]\n";
        return 2;
    }
    try
    {
        const std::string line_arg{ argv[3] };
        if (line_arg.empty() || line_arg.find_first_not_of("0123456789") != std::string::npos)
            throw std::runtime_error{ "Invalid line number" };
        const auto line{ std::stoul(line_arg) };
        if (!line) throw std::runtime_error{ "Line numbers start at 1" };
        auto request{ ReadRequest(argv[2], line) };
        bool stream{}, cancel{}, discard_chunks{}, json_lines{};
        std::filesystem::path output;
        for (int i = 4; i < argc; ++i)
        {
            const std::string_view option{ argv[i] };
            if (option == "--stream") { stream = true; continue; }
            if (option == "--json-lines") { stream = json_lines = true; continue; }
            if (option == "--discard-chunks") { stream = discard_chunks = true; continue; }
            if (option == "--cancel") { stream = cancel = true; continue; }
            if (++i >= argc) throw std::runtime_error{ "Missing option value" };
            const std::string value{ argv[i] };
            if (option == "--output") { output = value; continue; }
            if (option == "--file")
            {
                const auto split{ value.find('=') };
                if (split == std::string::npos || split == 0 || split + 1 == value.size())
                    throw std::runtime_error{ "Expected NAME=PATH" };
                const auto marker{ JsonString("@file:" + value.substr(0, split)) };
                const auto encoded{ JsonString(EncodeFile(value.substr(split + 1))) };
                std::size_t pos{};
                bool found{};
                while ((pos = request.find(marker, pos)) != std::string::npos)
                {
                    request.replace(pos, marker.size(), encoded);
                    pos += encoded.size();
                    found = true;
                }
                if (!found) throw std::runtime_error{ "File marker not found" };
                continue;
            }
            std::string key;
            if (option == "--host") key = "host";
            else if (option == "--port") key = "port";
            else if (option == "--key-env") key = "api_key";
            else throw std::runtime_error{ "Unknown option" };
            std::string setting{ value };
            if (option == "--key-env")
            {
                const char* secret{ std::getenv(value.c_str()) };
                if (!secret || !*secret) throw std::runtime_error{ "Key environment variable is unset" };
                setting = secret;
            }
            const auto last{ request.find_last_not_of(" \t\r\n") };
            if (last != std::string::npos && request[last] != '{') request += ',';
            request += JsonString(key) + ":" + JsonString(setting);
        }
        if (request.find("\"@file:") != std::string::npos)
            throw std::runtime_error{ "Unresolved file marker; supply --file NAME=PATH" };
        request += '}';
        using FileHandle = std::unique_ptr<std::FILE, decltype(&std::fclose)>;
        FileHandle file{ nullptr, &std::fclose };
        if (!output.empty())
        {
            // Create exclusively so an existing file cannot be overwritten in a race.
#ifdef _WIN32
            file.reset(_wfopen(output.c_str(), L"wbx"));
#else
            file.reset(std::fopen(output.c_str(), "wbx"));
#endif
            if (!file) throw std::runtime_error{ "Cannot open output" };
        }
#ifdef _WIN32
        if (output.empty()) _setmode(_fileno(stdout), _O_BINARY);
#endif
        const auto write = [&](std::string_view bytes)
        {
            if (file) return std::fwrite(bytes.data(), 1, bytes.size(), file.get()) == bytes.size();
            std::cout.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            return bool(std::cout);
        };
        const auto flush = [&]
        {
            if (file) return std::fflush(file.get()) == 0;
            std::cout.flush();
            return bool(std::cout);
        };
        hermit::Library library{ std::filesystem::path{ argv[1] } };
        bool received{}, write_failed{};
        const auto result{ stream ? library.Execute(request, [&](std::string_view chunk)
            {
                received = true;
                if (!discard_chunks)
                {
                    if (!write(chunk) || (json_lines && (chunk.empty() || chunk.back() != '\n') && !write("\n"))
                        || !flush())
                    {
                        write_failed = true;
                        return false;
                    }
                }
                return !cancel;
            }) : library.Execute(request) };
        if (write_failed) throw std::runtime_error{ "Cannot write output" };
        if (result.status == HERMIT_OK && !result.data.empty())
            if (!write(result.data)) throw std::runtime_error{ "Cannot write output" };
        if (!flush()) throw std::runtime_error{ "Cannot write output" };
        if (cancel && result.status == HERMIT_CANCELLED) return 0;
        if (cancel) throw std::runtime_error{ received ? "Stream did not report cancellation" : "No callback received for cancellation" };
        if (result.status != HERMIT_OK)
        {
            std::cerr << "Hermit status " << result.status << ", HTTP " << result.http_status << '\n';
            return 1;
        }
        return 0;
    }
    catch (const std::exception&) { std::cerr << "Unable to run Hermit example; check arguments and files.\n"; return 2; }
}
