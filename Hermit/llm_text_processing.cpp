#include <string>
#include <string_view>

#include "llm_api.hpp"
#include "log.hpp"

namespace hermit
{
    namespace llm
    {
        std::string RemoveDelimitedSections(std::string_view response, std::string_view start_marker, std::string_view end_marker)
        {
            std::string result{ response };

            if (start_marker.empty() || end_marker.empty())
            {
                return result;
            }

            std::string::size_type first{};
            while ((first = result.find(start_marker, first)) != std::string::npos)
            {
                const std::string::size_type last{ result.find(end_marker, first + start_marker.size()) };
                if (last != std::string::npos)
                {
                    const std::string::size_type remove_length{ (last + end_marker.size()) - first };
                    HERMIT_LOG(info) << "Delimited section removed.\n```\n" << result.substr(first, remove_length) << "\n```\n";
                    result.erase(first, remove_length);
                }
                else
                {
                    break;
                }
            }

            if (result != response)
            {
                HERMIT_LOG(info) << "Delimited sections removed.\n```\n" << result << "\n```\n";
            }

            return result;
        }

    } // namespace llm
} // namespace hermit
