#ifndef HERMIT_LOG_TYPES_HPP
#define HERMIT_LOG_TYPES_HPP

namespace hermit::log
{
    enum class SeverityLevel
    {
        kTrace,
        kDebug,
        kInfo,
        kWarning,
        kError,
        kFatal
    };
}

#endif
