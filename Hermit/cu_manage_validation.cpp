#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <string>
#include <string_view>

#include <boost/url.hpp>

#include "cu_manage_validation_internal.hpp"

namespace hermit
{
    namespace cu
    {
        namespace detail
        {
            bool IsSafeUserdataPath(std::string_view path, bool allow_empty)
            {
                if (path.empty()) return allow_empty;
                if (path.front() == '/' || path.front() == '\\' || path.find('\\') != std::string_view::npos
                    || path.find(':') != std::string_view::npos || path.find('%') != std::string_view::npos)
                {
                    return false;
                }
                std::size_t segment_start{};
                while (segment_start <= path.size())
                {
                    const std::size_t separator{ path.find('/', segment_start) };
                    const std::string_view segment{ path.substr(segment_start,
                        separator == std::string_view::npos ? path.size() - segment_start : separator - segment_start) };
                    if (segment.empty() || segment == "." || segment == "..") return false;
                    if (separator == std::string_view::npos) break;
                    segment_start = separator + 1;
                }
                return true;
            }

            bool IsSafeComfyUserId(std::string_view user_id)
            {
                return !user_id.empty() && std::all_of(user_id.begin(), user_id.end(), [](unsigned char character)
                {
                    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                        || (character >= '0' && character <= '9') || character == '-' || character == '_';
                });
            }

            bool IsCanonicalComfyUuid(std::string_view value)
            {
                return value.size() == 36 && std::all_of(value.begin(), value.end(), [position = std::size_t{}](char character) mutable
                {
                    const bool separator{ position == 8 || position == 13 || position == 18 || position == 23 };
                    const bool valid{ separator ? character == '-' : (character >= '0' && character <= '9')
                        || (character >= 'a' && character <= 'f') || (character >= 'A' && character <= 'F') };
                    ++position;
                    return valid;
                });
            }

            bool IsSafeComfyExportName(std::string_view value)
            {
                return value.size() > 4 && value.ends_with(".zip")
                    && std::all_of(value.begin(), value.end() - 4, [](unsigned char character)
                    {
                        return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
                            || (character >= '0' && character <= '9') || character == '_' || character == '-';
                    });
            }

            std::string NormalizeAssetHash(std::string hash)
            {
                const auto is_space = [](unsigned char character) { return std::isspace(character) != 0; };
                hash.erase(hash.begin(), std::find_if_not(hash.begin(), hash.end(), is_space));
                hash.erase(std::find_if_not(hash.rbegin(), hash.rend(), is_space).base(), hash.end());
                std::transform(hash.begin(), hash.end(), hash.begin(), [](unsigned char character)
                    { return static_cast<char>(std::tolower(character)); });
                if (hash.size() != 71 || hash.compare(0, 7, "blake3:") != 0
                    || !std::all_of(hash.begin() + 7, hash.end(), [](unsigned char character)
                        { return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f'); }))
                    throw std::invalid_argument{ "ComfyUI asset hash must be blake3 followed by 64 hexadecimal digits" };
                return hash;
            }

            bool IsSafeApiPath(std::string_view target)
            {
                if (target.empty() || target.front() != '/' || target.starts_with("//") || target.find('#') != std::string_view::npos
                    || target.find('\\') != std::string_view::npos
                    || std::any_of(target.begin(), target.end(), [](unsigned char character)
                        { return character <= 0x20 || character == 0x7f; }))
                {
                    return false;
                }
                const std::string_view path{ target.substr(0, target.find('?')) };
                const std::string decoded_path{ boost::urls::pct_string_view{ path }.decode() };
                std::size_t segment_start{};
                while (segment_start <= decoded_path.size())
                {
                    const std::size_t segment_end{ decoded_path.find('/', segment_start) };
                    const std::string_view segment{ decoded_path.data() + segment_start,
                        (segment_end == std::string::npos ? decoded_path.size() : segment_end) - segment_start };
                    if (segment == "." || segment == "..") return false;
                    if (segment_end == std::string::npos) break;
                    segment_start = segment_end + 1;
                }
                return true;
            }

        }
    }
}
