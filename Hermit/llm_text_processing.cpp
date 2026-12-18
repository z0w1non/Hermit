#include <string>
#include <string_view>
#include <vector>

#include "llm_api.hpp"
#include "log.hpp"

namespace hermit
{
    namespace llm
    {
        namespace
        {
            class MarkerSearch
            {
            public:
                explicit MarkerSearch(std::string_view marker) : marker_{ marker }
                {
                    constexpr std::size_t kShortMarkerLength{ 16 };
                    if (marker.size() <= kShortMarkerLength) return;
                    prefix_.resize(marker.size());
                    for (std::size_t index{ 1 }, matched{}; index < marker.size(); ++index)
                    {
                        while (matched != 0 && marker[index] != marker[matched]) matched = prefix_[matched - 1];
                        if (marker[index] == marker[matched]) ++matched;
                        prefix_[index] = matched;
                    }
                }

                std::size_t Find(std::string_view text, std::size_t start) const
                {
                    if (prefix_.empty()) return text.find(marker_, start);
                    for (std::size_t index{ start }, matched{}; index < text.size(); ++index)
                    {
                        while (matched != 0 && text[index] != marker_[matched]) matched = prefix_[matched - 1];
                        if (text[index] == marker_[matched]) ++matched;
                        if (matched == marker_.size()) return index + 1 - matched;
                    }
                    return std::string_view::npos;
                }

            private:
                std::string_view marker_;
                std::vector<std::size_t> prefix_;
            };
        }

        std::string RemoveDelimitedSections(std::string_view response, std::string_view start_marker, std::string_view end_marker)
        {
            if (start_marker.empty() || end_marker.empty()
                || start_marker.size() > response.size() || end_marker.size() > response.size())
            {
                return std::string{ response };
            }

            const MarkerSearch start_search{ start_marker };
            const MarkerSearch end_search{ end_marker };
            std::string result;
            result.reserve(response.size());
            std::string_view::size_type position{};
            for (;;)
            {
                const std::string_view::size_type first{ start_search.Find(response, position) };
                if (first == std::string_view::npos) break;
                const std::string_view::size_type last{ end_search.Find(response, first + start_marker.size()) };
                if (last == std::string_view::npos) break;
                result.append(response.substr(position, first - position));
                const std::size_t remove_length{ last + end_marker.size() - first };
                HERMIT_LOG(debug) << "Delimited section removed (" << remove_length << " bytes)";
                position = last + end_marker.size();
            }
            result.append(response.substr(position));

            if (result != response)
            {
                HERMIT_LOG(debug) << "Delimited sections removed";
            }

            return result;
        }

    } // namespace llm
} // namespace hermit
