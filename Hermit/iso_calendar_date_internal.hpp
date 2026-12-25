#ifndef HERMIT_ISO_CALENDAR_DATE_INTERNAL_HPP
#define HERMIT_ISO_CALENDAR_DATE_INTERNAL_HPP

#include <chrono>
#include <cstddef>
#include <string_view>

namespace hermit::internal
{
    inline bool IsIsoCalendarDate(std::string_view value)
    {
        if (value.size() != 10 || value[4] != '-' || value[7] != '-') return false;
        int year{};
        unsigned int month{}, day{};
        for (std::size_t index{}; index < value.size(); ++index)
        {
            if (index == 4 || index == 7) continue;
            const char character{ value[index] };
            if (character < '0' || character > '9') return false;
            const auto digit{ static_cast<unsigned int>(character - '0') };
            if (index < 4) year = year * 10 + static_cast<int>(digit);
            else if (index < 7) month = month * 10 + digit;
            else day = day * 10 + digit;
        }
        return year >= 1 && std::chrono::year_month_day{ std::chrono::year{ year },
            std::chrono::month{ month }, std::chrono::day{ day } }.ok();
    }
}

#endif
