#ifndef HERMIT_BACKEND_FAILURE_INTERNAL_HPP
#define HERMIT_BACKEND_FAILURE_INTERNAL_HPP

#include <boost/exception/info.hpp>
#include <cstdint>

namespace hermit::internal
{
    enum class FailureKind { kAuthentication, kRateLimit, kInvalidRequest, kServer, kTransport, kOther };
    enum class RetryAdvice { kNever, kOnlyIfIdempotentAndUnsent };

    struct FailureClassification
    {
        FailureKind kind;
        RetryAdvice retry;
    };
    using FailureInfo = boost::error_info<struct TagBackendFailure, FailureClassification>;
    using RetryAfterSeconds = boost::error_info<struct TagRetryAfterSeconds, std::uint64_t>;

    constexpr FailureClassification ClassifyFailure(int status, bool transport_failure, bool request_sent, bool idempotent) noexcept
    {
        const auto retry = !request_sent && idempotent ? RetryAdvice::kOnlyIfIdempotentAndUnsent : RetryAdvice::kNever;
        if (transport_failure) return { FailureKind::kTransport, retry };
        if (status == 401 || status == 403) return { FailureKind::kAuthentication, RetryAdvice::kNever };
        if (status == 429) return { FailureKind::kRateLimit, retry };
        if (status >= 400 && status < 500) return { FailureKind::kInvalidRequest, RetryAdvice::kNever };
        if (status >= 500 && status < 600) return { FailureKind::kServer, retry };
        return { FailureKind::kOther, RetryAdvice::kNever };
    }
}

#endif
