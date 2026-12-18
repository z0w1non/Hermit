#ifndef HERMIT_RUNTIME_OUTPUT_INTERNAL_HPP
#define HERMIT_RUNTIME_OUTPUT_INTERNAL_HPP

#include <ios>
#include <ostream>
#include <string_view>

#include "errors.hpp"

namespace hermit::runtime_internal
{
    inline void WriteStreamOutput(std::ostream& output, std::string_view chunk, bool newline = false)
    {
        try
        {
            if (!chunk.empty()) output.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
            if (newline) output.put('\n');
            output.flush();
        }
        catch (const std::ios_base::failure&)
        {
            hermit::ThrowException(IoException{} << error_info::Description{ "Unable to write standard output." });
        }
        if (!output)
            hermit::ThrowException(IoException{} << error_info::Description{ "Unable to write standard output." });
    }
}

#endif
