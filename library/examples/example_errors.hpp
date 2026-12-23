#ifndef HERMIT_EXAMPLE_ERRORS_HPP
#define HERMIT_EXAMPLE_ERRORS_HPP

#include <iostream>

#include <hermit/library.hpp>

inline void ReportFailure(const hermit::LibraryResult& result)
{
    std::cerr << "Hermit status " << result.status << ", HTTP " << result.http_status << '\n';
}

#endif
